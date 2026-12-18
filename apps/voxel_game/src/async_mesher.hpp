// CPU-only asynchronous chunk meshing on the application's shared ws::jobs
// pool. Workers consume immutable snapshots and return their meshes; only the
// owner thread reads those Results. No renderer, GPU, World or mesher state is
// touched by a worker.
#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <utility>
#include <vector>

#include <ws/jobs/job_system.hpp>

#include "chunk_occlusion.hpp"
#include "world.hpp"

namespace voxel {

class AsyncChunkMesher {
 public:
  // Bound on DISTINCT busy addresses, independent of the world's extent.
  // Completed results remain address-keyed until the renderer takes them;
  // unload() reclaims both those results and the revision bookkeeping.
  static constexpr std::size_t kQueueCapacity = 256;

  struct Stats {
    std::size_t queued = 0;
    std::size_t completed = 0;
    std::size_t tracked = 0;
    std::uint64_t coalesced = 0;
    std::uint64_t stale_discarded = 0;
  };

  explicit AsyncChunkMesher(ws::jobs::JobSystem& jobs) : jobs_(jobs) {}

  ~AsyncChunkMesher() { clear(); }

  AsyncChunkMesher(const AsyncChunkMesher&) = delete;
  AsyncChunkMesher& operator=(const AsyncChunkMesher&) = delete;

  // Owner-thread state, like the renderer that owns this object. New and
  // replacement jobs use the origin at submission time; JobSystem's three
  // priority bands replace the old private worker's linear queue scan.
  void set_priority_origin(float x, float z) noexcept {
    origin_x_ = x;
    origin_z_ = z;
  }

  // Returns false when the address is unloaded or the bounded admission
  // policy rejects it. A same-address request cooperatively cancels and
  // replaces the previous job, so only the newest snapshot can be taken.
  bool request(const World& world, int cx, int cy, int cz) {
    if (cy < 0 || cy >= kVerticalSections || !world.has_chunk(cx, cz)) {
      return false;
    }
    const SectionCoord address{cx, cy, cz};
    auto found = entries_.find(address);
    if (found == entries_.end() && busy_count() >= kQueueCapacity) {
      auto farthest = entries_.end();
      float farthest_d2 = -1.0f;
      for (auto it = entries_.begin(); it != entries_.end(); ++it) {
        if (!it->second.job.busy()) continue;
        const float d2 = distance_sq(it->first.x, it->first.z);
        if (d2 > farthest_d2) {
          farthest = it;
          farthest_d2 = d2;
        }
      }
      if (farthest == entries_.end() || distance_sq(cx, cz) >= farthest_d2) {
        return false;
      }
      farthest->second.job.request_cancel();
      entries_.erase(farthest);
      found = entries_.end();
    }

    if (found == entries_.end()) {
      found = entries_.emplace(address, Entry{}).first;
    } else {
      if (found->second.job.busy()) {
        ++coalesced_;
      } else if (found->second.ready.has_value() ||
                 found->second.job.state() == ws::jobs::JobState::done) {
        // A cached or untaken terminal mesh is invalidated by the newer snapshot.
        ++stale_discarded_;
      }
      if (found->second.ready.has_value()) {
        found->second.scratch = std::move(found->second.ready->classes);
        found->second.ready.reset();
      }
      found->second.job.request_cancel();
    }

    Entry& entry = found->second;
    const std::uint64_t revision = ++entry.revision;
    Job input{world.snapshot_chunk(cx, cy, cz, revision)};
    input.result.classes.swap(entry.scratch);
    const ws::jobs::Priority priority = priority_for(distance_sq(cx, cz));
    entry.job = jobs_.submit<MeshResult>(
        [input = std::move(input)](ws::jobs::JobContext& context) mutable
        -> ws::core::Result<MeshResult> {
          WS_TRY(context.check_cancel());
          MeshResult& result = input.result;
          result.revision = input.snapshot.revision;
          const auto mesh_start = std::chrono::steady_clock::now();
          mesh_chunk_snapshot(input.snapshot, result.classes);
          result.visibility =
              occlusion::build_section_visibility(input.snapshot);
          result.mesh_ms = std::chrono::duration<float, std::milli>(
              std::chrono::steady_clock::now() - mesh_start).count();
          for (const CpuMeshData& geometry : result.classes) {
            result.vertex_count +=
                static_cast<std::uint32_t>(geometry.vertices.size());
            result.index_count +=
                static_cast<std::uint32_t>(geometry.indices.size());
          }
          WS_TRY(context.check_cancel());
          return std::move(result);
        }, priority);
    return true;
  }

  bool request(const World& world, int cx, int cz) {
    return request(world, cx, 0, cz);
  }

  // Converts a terminal handle at most once into the address-keyed ready cache.
  // `ready` can wait for byte admission without a second unbounded app queue;
  // `consumed` means a failed, cancelled, or stale result was discarded.
  enum class CompletionPoll : std::uint8_t { none, ready, consumed };
  CompletionPoll poll_completed(int cx, int cy, int cz) {
    auto found = entries_.find(SectionCoord{cx, cy, cz});
    if (found == entries_.end()) return CompletionPoll::none;
    Entry& entry = found->second;
    if (entry.ready.has_value()) return CompletionPoll::ready;
    const ws::jobs::JobState state = entry.job.state();
    if (state != ws::jobs::JobState::done &&
        state != ws::jobs::JobState::failed &&
        state != ws::jobs::JobState::cancelled) {
      return CompletionPoll::none;
    }
    auto result = entry.job.take();
    entry.job = {};
    if (!result) return CompletionPoll::consumed;
    if (result->revision != entry.revision) {
      ++stale_discarded_;
      return CompletionPoll::consumed;
    }
    entry.ready.emplace(std::move(*result));
    return CompletionPoll::ready;
  }

  [[nodiscard]] std::uint64_t completed_upload_bytes(int cx, int cy, int cz) {
    auto found = entries_.find(SectionCoord{cx, cy, cz});
    if (found == entries_.end() || !found->second.ready.has_value()) return 0;
    std::uint64_t bytes = 0;
    for (const CpuMeshData& geometry : found->second.ready->classes) {
      bytes += static_cast<std::uint64_t>(geometry.vertices.size()) * 12u +
               static_cast<std::uint64_t>(geometry.indices.size()) * 4u;
    }
    return bytes;
  }

  bool take_completed(int cx, int cy, int cz, std::vector<CpuMeshData>& out,
                      float& mesh_ms, std::uint32_t& vertex_count,
                      std::uint32_t& index_count,
                      occlusion::SectionVisibility* visibility = nullptr) {
    auto found = entries_.find(SectionCoord{cx, cy, cz});
    if (found == entries_.end() ||
        poll_completed(cx, cy, cz) != CompletionPoll::ready) return false;
    Entry& entry = found->second;
    MeshResult result = std::move(*entry.ready);
    entry.ready.reset();
    out.swap(result.classes);
    mesh_ms = result.mesh_ms;
    vertex_count = result.vertex_count;
    index_count = result.index_count;
    if (visibility != nullptr) *visibility = result.visibility;
    // Retain the consumer's previous vectors for this section's next job.
    entry.scratch.swap(result.classes);
    return true;
  }

  bool take_completed(int cx, int cz, std::vector<CpuMeshData>& out,
                      float& mesh_ms, std::uint32_t& vertex_count,
                      std::uint32_t& index_count,
                      occlusion::SectionVisibility* visibility = nullptr) {
    return take_completed(cx, 0, cz, out, mesh_ms, vertex_count, index_count,
                          visibility);
  }

  // True while this address still owns a live or untaken terminal handle.
  // False after a failed Result was consumed, which lets the renderer put a
  // meshing section back into its dirty state instead of stranding it there.
  [[nodiscard]] bool has_job(int cx, int cy, int cz) const {
    const auto found = entries_.find(SectionCoord{cx, cy, cz});
    return found != entries_.end() &&
           (found->second.ready.has_value() || !found->second.job.null());
  }

  [[nodiscard]] bool has_job(int cx, int cz) const {
    return has_job(cx, 0, cz);
  }

  // Cancels and forgets one address. A running worker owns only its snapshot,
  // so erasing the handle cannot strand a pointer back into this object.
  bool unload(int cx, int cy, int cz) {
    const auto found = entries_.find(SectionCoord{cx, cy, cz});
    if (found == entries_.end()) return false;
    found->second.job.request_cancel();
    entries_.erase(found);
    return true;
  }

  bool unload(int cx, int cz) {
    bool unloaded = false;
    for (int cy = 0; cy < kVerticalSections; ++cy) {
      unloaded = unload(cx, cy, cz) || unloaded;
    }
    return unloaded;
  }

  // Shutdown joins every job still owned here before the snapshots/results
  // are released. Jobs already displaced by admission own themselves and have
  // no route back into this object.
  void clear() {
    for (auto& [address, entry] : entries_) entry.job.request_cancel();
    for (auto& [address, entry] : entries_) (void)entry.job.wait();
    entries_.clear();
  }

  [[nodiscard]] Stats stats() const {
    Stats out;
    out.tracked = entries_.size();
    for (const auto& [address, entry] : entries_) {
      if (entry.job.busy()) ++out.queued;
      if (entry.ready.has_value() ||
          entry.job.state() == ws::jobs::JobState::done) ++out.completed;
    }
    out.coalesced = coalesced_;
    out.stale_discarded = stale_discarded_;
    return out;
  }

 private:
  struct MeshResult {
    std::uint64_t revision = 0;
    float mesh_ms = 0.0f;
    std::uint32_t vertex_count = 0;
    std::uint32_t index_count = 0;
    occlusion::SectionVisibility visibility{};
    std::vector<CpuMeshData> classes;
  };
  struct Job {
    ChunkMeshSnapshot snapshot{};
    MeshResult result{};
  };
  struct Entry {
    std::uint64_t revision = 0;
    ws::jobs::JobHandle<MeshResult> job{};
    std::optional<MeshResult> ready;
    std::vector<CpuMeshData> scratch;
  };
  using EntryBook = std::map<SectionCoord, Entry>;

  [[nodiscard]] float distance_sq(int cx, int cz) const noexcept {
    const float dx =
        (static_cast<float>(cx) + 0.5f) * kChunkSizeX - origin_x_;
    const float dz =
        (static_cast<float>(cz) + 0.5f) * kChunkSizeZ - origin_z_;
    return dx * dx + dz * dz;
  }

  [[nodiscard]] static ws::jobs::Priority priority_for(float d2) noexcept {
    if (d2 <= 64.0f * 64.0f) return ws::jobs::Priority::high;
    if (d2 <= 192.0f * 192.0f) return ws::jobs::Priority::normal;
    return ws::jobs::Priority::low;
  }

  [[nodiscard]] std::size_t busy_count() const noexcept {
    std::size_t count = 0;
    for (const auto& [address, entry] : entries_) {
      if (entry.job.busy()) ++count;
    }
    return count;
  }

  ws::jobs::JobSystem& jobs_;
  float origin_x_ = 0.0f;
  float origin_z_ = 0.0f;
  EntryBook entries_;
  std::uint64_t coalesced_ = 0;
  std::uint64_t stale_discarded_ = 0;
};

}  // namespace voxel
