#include "chunk_streamer.hpp"

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

#include <ws/jobs/errors.hpp>
#include <ws/world/chunk_state.hpp>

namespace voxel {
namespace {

using ws::world::ChunkCoord;
using ws::world::ChunkLifecycle;

[[nodiscard]] ws::jobs::Priority priority_for(int distance) noexcept {
  if (distance <= 2) return ws::jobs::Priority::high;
  if (distance <= 6) return ws::jobs::Priority::normal;
  return ws::jobs::Priority::low;
}

}  // namespace

ChunkStreamer::ChunkStreamer(ws::jobs::JobSystem& jobs, Generator generator,
                             Config config, UnloadCallback on_unload)
    : jobs_(jobs),
      on_unload_(std::move(on_unload)) {
  set_config(config);
  reset_generator(std::move(generator));
}

ChunkStreamer::ChunkStreamer(ws::jobs::JobSystem& jobs, Generator generator)
    : ChunkStreamer(jobs, std::move(generator), Config{}, {}) {}

ChunkStreamer::~ChunkStreamer() { clear(); }

void ChunkStreamer::reset_generator(Generator generator,
                                    AdmissionPredicate admission) {
  if (!generator) {
    reset_source({}, std::move(admission));
    return;
  }
  reset_source(
      [generator = std::move(generator)](
          ChunkCoord address, const ws::jobs::CancelToken& cancel)
          -> ws::core::Result<ChunkLoad> {
        auto generated = generator(address, cancel);
        if (!generated) {
          return ws::core::unexpected<ws::core::Error>(
              std::move(generated.error()));
        }
        return ChunkLoad{std::move(*generated), ChunkOrigin::generated};
      },
      std::move(admission));
}

void ChunkStreamer::reset_source(Source source,
                                 AdmissionPredicate admission) {
  clear();
  source_ = std::move(source);
  admission_ = std::move(admission);
}

void ChunkStreamer::set_config(Config config) noexcept {
  config.view_radius = std::max(0, config.view_radius);
  config.keep_radius = std::max(config.view_radius, config.keep_radius);
  config_ = config;
}

int ChunkStreamer::distance(ChunkCoord address, ChunkCoord focus) const
    noexcept {
  return std::max(std::abs(address.x - focus.x), std::abs(address.z - focus.z));
}

void ChunkStreamer::cancel_outside(ChunkCoord focus) {
  for (auto& [address, request] : requests_) {
    if (distance(address, focus) > config_.keep_radius) {
      request.job.request_cancel();
    }
  }
}

void ChunkStreamer::integrate_completed(World& world, ChunkCoord focus) {
  std::size_t integrated = 0;
  for (auto it = requests_.begin();
       it != requests_.end() && integrated < config_.max_completions_per_update;) {
    Request& request = it->second;
    const ws::jobs::JobState state = request.job.state();
    if (state != ws::jobs::JobState::done &&
        state != ws::jobs::JobState::failed &&
        state != ws::jobs::JobState::cancelled) {
      ++it;
      continue;
    }

    const ChunkCoord address = it->first;
    auto generated = request.job.take();
    request.job = {};
    it = requests_.erase(it);
    ++integrated;

    if (admission_ && !admission_(address)) {
      ++discards_;
      continue;  // terminal out-of-plan work must not be admitted again
    }
    if (!generated) {
      if (state == ws::jobs::JobState::cancelled) {
        ++cancellations_;
      } else {
        ++failures_;
      }
      continue;  // erasing the record is the generating -> absent edge
    }
    if (distance(address, focus) > config_.keep_radius ||
        world.has_chunk(address.x, address.z)) {
      // A late result is disposable outside the keep band, and must NEVER
      // replace cells loaded or edited by another owner while it was running.
      ++discards_;
      continue;
    }

    Chunk& destination = world.load_chunk(address.x, address.z);
    destination = std::move(generated->chunk);
    destination.coord = address;
    destination.state.lifecycle = ChunkLifecycle::kGenerating;
    (void)ws::world::transition(destination.state.lifecycle,
                                ChunkLifecycle::kResident);
    destination.state.mark_dirty(ws::world::DirtyFlag::kMesh);
    (void)ws::world::transition(destination.state.lifecycle,
                                ChunkLifecycle::kDirty);
    ++completions_;
    if (generated->origin == ChunkOrigin::saved) {
      ++saved_loads_;
    } else {
      ++generated_chunks_;
    }
  }
}

void ChunkStreamer::admit(World& world, ChunkCoord focus) {
  if (!source_ || config_.max_requests_per_update == 0) return;
  struct Candidate {
    ChunkCoord address;
    int distance;
  };
  std::vector<Candidate> candidates;
  for (int dz = -config_.view_radius; dz <= config_.view_radius; ++dz) {
    for (int dx = -config_.view_radius; dx <= config_.view_radius; ++dx) {
      const ChunkCoord address{focus.x + dx, focus.z + dz};
      const int d = std::max(std::abs(dx), std::abs(dz));
      if ((!admission_ || admission_(address)) &&
          !world.has_chunk(address.x, address.z) &&
          requests_.find(address) == requests_.end()) {
        candidates.push_back(Candidate{address, d});
      }
    }
  }
  std::sort(candidates.begin(), candidates.end(),
            [](const Candidate& left, const Candidate& right) {
              if (left.distance != right.distance) {
                return left.distance < right.distance;
              }
              return ws::world::ChunkAddressLess{}(left.address, right.address);
            });

  std::size_t admitted = 0;
  for (const Candidate& candidate : candidates) {
    if (admitted >= config_.max_requests_per_update ||
        requests_.size() >= config_.max_in_flight) {
      break;
    }
    auto [it, inserted] = requests_.emplace(candidate.address, Request{});
    if (!inserted) continue;
    Request& request = it->second;
    (void)ws::world::transition(request.lifecycle, ChunkLifecycle::kRequested);
    (void)ws::world::transition(request.lifecycle, ChunkLifecycle::kGenerating);
    const ChunkCoord address = candidate.address;
    const Source source = source_;
    request.job = jobs_.submit<ChunkLoad>(
        [source, address](ws::jobs::JobContext& context) {
          return source(address, context.token());
        }, priority_for(candidate.distance));
    ++admitted;
    ++requests_submitted_;
  }
}

void ChunkStreamer::evict(World& world, ChunkCoord focus) {
  struct Candidate {
    ChunkCoord address;
    int distance;
  };
  std::vector<Candidate> candidates;
  unsaved_outside_ = 0;
  world.for_each_chunk([&](int cx, int cz) {
    const ChunkCoord address{cx, cz};
    if (distance(address, focus) <= config_.keep_radius) return;
    const Chunk* chunk = world.find_chunk(cx, cz);
    if (chunk == nullptr) return;
    if (chunk->state.is_dirty(ws::world::DirtyFlag::kSave) ||
        chunk->state.lifecycle == ChunkLifecycle::kSaving) {
      ++unsaved_outside_;
      return;
    }
    candidates.push_back(Candidate{address, distance(address, focus)});
  });
  std::sort(candidates.begin(), candidates.end(),
            [](const Candidate& left, const Candidate& right) {
              if (left.distance != right.distance) {
                return left.distance > right.distance;
              }
              return ws::world::ChunkAddressLess{}(left.address, right.address);
            });

  std::size_t unloaded = 0;
  for (const Candidate& candidate : candidates) {
    if (unloaded >= config_.max_unloads_per_update) break;
    Chunk* chunk = world.find_chunk(candidate.address.x, candidate.address.z);
    if (chunk == nullptr) continue;
    if (chunk->state.lifecycle != ChunkLifecycle::kEvictable &&
        !ws::world::transition(chunk->state.lifecycle,
                               ChunkLifecycle::kEvictable)) {
      continue;  // notably saving: the last cell copy cannot disappear yet
    }
    if (on_unload_) on_unload_(candidate.address.x, candidate.address.z);
    if (world.unload_chunk(candidate.address.x, candidate.address.z)) {
      ++unloaded;
      ++unloads_;  // the directory erasure is the evictable -> absent edge
    }
  }
}

void ChunkStreamer::update(World& world, float focus_x, float focus_z) {
  // floor, not a truncating cast: -0.2 belongs to chunk -1, not chunk 0.
  const auto cell = ws::world::block_of(
      static_cast<int>(std::floor(focus_x)), 0,
      static_cast<int>(std::floor(focus_z)), kChunkSizeX, kChunkSizeZ);
  const ChunkCoord focus = cell.chunk;
  cancel_outside(focus);
  integrate_completed(world, focus);
  admit(world, focus);
  evict(world, focus);
}

void ChunkStreamer::clear() {
  for (auto& [address, request] : requests_) request.job.request_cancel();
  for (auto& [address, request] : requests_) (void)request.job.wait();
  requests_.clear();
}

ChunkStreamer::Stats ChunkStreamer::stats() const noexcept {
  Stats stats;
  stats.in_flight = requests_.size();
  stats.unsaved_outside = unsaved_outside_;
  stats.requests = requests_submitted_;
  stats.completions = completions_;
  stats.saved_loads = saved_loads_;
  stats.generated_chunks = generated_chunks_;
  stats.cancellations = cancellations_;
  stats.failures = failures_;
  stats.discards = discards_;
  stats.unloads = unloads_;
  return stats;
}

}  // namespace voxel
