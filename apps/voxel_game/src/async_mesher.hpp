// CPU-only asynchronous chunk meshing. No renderer or GPU dependency.
#pragma once

#include <condition_variable>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

#include "world.hpp"

namespace voxel {

class AsyncChunkMesher {
 public:
  // The in-flight queue DEPTH, deliberately independent of the loaded set.
  // A streaming world has no fixed chunk count, so a queue sized from one
  // would size its memory from one too (and a fixed 16x16 region's depth
  // would silently become a 256-world cap as the loaded set grows). This
  // bounds how many chunks may be mid-mesh at once; coalescing keeps one
  // pending job per chunk address.
  static constexpr std::size_t kQueueCapacity = 256;

  struct Stats {
    std::size_t queued = 0;
    std::size_t completed = 0;
    std::uint64_t coalesced = 0;
    std::uint64_t stale_discarded = 0;
  };

  AsyncChunkMesher()
      : jobs_(std::make_unique<Job[]>(kQueueCapacity)),
        worker_(&AsyncChunkMesher::worker_loop, this) {}

  ~AsyncChunkMesher() {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      stopping_ = true;
    }
    cv_.notify_all();
    if (worker_.joinable()) worker_.join();
  }

  AsyncChunkMesher(const AsyncChunkMesher&) = delete;
  AsyncChunkMesher& operator=(const AsyncChunkMesher&) = delete;

  void set_priority_origin(float x, float z) {
    std::lock_guard<std::mutex> lock(mutex_);
    origin_x_ = x;
    origin_z_ = z;
  }

  void request(const World& world, int cx, int cz) {
    // The old fixed extent's bounds check becomes the directory's
    // membership test. An unloaded chunk has nothing to mesh - the mesher
    // never materializes one, exactly like World's reads.
    if (!world.has_chunk(cx, cz)) return;
    std::lock_guard<std::mutex> lock(mutex_);
    const ws::world::ChunkCoord address{cx, cz};
    const std::uint64_t revision = ++revisions_[address];
    auto published = completed_.find(address);
    if (published != completed_.end()) published->second.ready = false;
    Job job{world.snapshot_chunk(cx, cz, revision)};

    for (std::size_t i = 0; i < queue_count_; ++i) {
      if (jobs_[i].snapshot.cx == cx && jobs_[i].snapshot.cz == cz) {
        jobs_[i] = std::move(job);
        ++coalesced_;
        cv_.notify_one();
        return;
      }
    }

    // A full queue holds kQueueCapacity DISTINCT chunks, not the whole
    // world, so eviction is now the ordinary case rather than a defensive
    // branch: drop the farthest queued job and keep the near one.
    if (queue_count_ == kQueueCapacity) {
      std::size_t farthest = 0;
      float farthest_d2 = -1.0f;
      for (std::size_t i = 0; i < queue_count_; ++i) {
        const float d2 = distance_sq(jobs_[i].snapshot.cx,
                                     jobs_[i].snapshot.cz);
        if (d2 > farthest_d2) { farthest_d2 = d2; farthest = i; }
      }
      if (distance_sq(cx, cz) >= farthest_d2) return;
      jobs_[farthest] = std::move(job);
      cv_.notify_one();
      return;
    }
    jobs_[queue_count_++] = std::move(job);
    cv_.notify_one();
  }

  // Transfers the latest completed CPU result to the caller. This is the
  // only consumer operation; callers decide when/how to upload it.
  bool take_completed(int cx, int cz, std::vector<CpuMeshData>& out,
                      float& mesh_ms, std::uint32_t& vertex_count,
                      std::uint32_t& index_count) {
    std::lock_guard<std::mutex> lock(mutex_);
    const ws::world::ChunkCoord address{cx, cz};
    auto found = completed_.find(address);
    if (found == completed_.end()) return false;
    Result& result = found->second;
    if (!result.ready) return false;
    const auto revision = revisions_.find(address);
    if (revision == revisions_.end() || result.revision != revision->second) {
      result.ready = false;
      ++stale_discarded_;
      return false;
    }
    out.swap(result.tiles);
    mesh_ms = result.mesh_ms;
    vertex_count = result.vertex_count;
    index_count = result.index_count;
    result.ready = false;
    return true;
  }

  [[nodiscard]] Stats stats() const {
    std::lock_guard<std::mutex> lock(mutex_);
    Stats out;
    out.queued = queue_count_;
    for (const auto& entry : completed_) {
      if (entry.second.ready) ++out.completed;
    }
    out.coalesced = coalesced_;
    out.stale_discarded = stale_discarded_;
    return out;
  }

 private:
  struct Job { ChunkMeshSnapshot snapshot{}; };
  struct Result {
    bool ready = false;
    std::uint64_t revision = 0;
    float mesh_ms = 0.0f;
    std::uint32_t vertex_count = 0;
    std::uint32_t index_count = 0;
    std::vector<CpuMeshData> tiles;
  };

  // Address-keyed (not slot-indexed) bookkeeping: the revision a chunk's
  // next build must match, and the last result it published. The ordered
  // z-major map keeps the walk deterministic like the directory it
  // mirrors. Entries accumulate per DISTINCT chunk ever meshed; T2.3
  // (the chunk lifecycle) is where an unload reclaims them.
  using RevisionBook = std::map<ws::world::ChunkCoord, std::uint64_t,
                               ws::world::ChunkAddressLess>;
  using ResultBook = std::map<ws::world::ChunkCoord, Result,
                              ws::world::ChunkAddressLess>;

  [[nodiscard]] float distance_sq(int cx, int cz) const {
    const float dx = (static_cast<float>(cx) + 0.5f) * kChunkSizeX - origin_x_;
    const float dz = (static_cast<float>(cz) + 0.5f) * kChunkSizeZ - origin_z_;
    return dx * dx + dz * dz;
  }

  void worker_loop() {
    for (;;) {
      Job job;
      {
        std::unique_lock<std::mutex> lock(mutex_);
        cv_.wait(lock, [this] { return stopping_ || queue_count_ != 0; });
        if (stopping_ && queue_count_ == 0) return;
        std::size_t best = 0;
        float best_d2 = std::numeric_limits<float>::max();
        for (std::size_t i = 0; i < queue_count_; ++i) {
          const float d2 = distance_sq(jobs_[i].snapshot.cx,
                                        jobs_[i].snapshot.cz);
          if (d2 < best_d2) { best_d2 = d2; best = i; }
        }
        job = std::move(jobs_[best]);
        --queue_count_;
        if (best != queue_count_) jobs_[best] = std::move(jobs_[queue_count_]);
      }

      Result result;
      result.revision = job.snapshot.revision;
      const ws::world::ChunkCoord address{job.snapshot.cx, job.snapshot.cz};
      // The consumer swaps its previous scratch buffers back into this
      // chunk's slot. Reclaim them before meshing so each chunk reuses its
      // own tile-vector capacities instead of allocating on every edit.
      {
        std::lock_guard<std::mutex> lock(mutex_);
        auto published = completed_.find(address);
        if (published != completed_.end()) result.tiles.swap(published->second.tiles);
      }
      const auto mesh_start = std::chrono::steady_clock::now();
      mesh_chunk_snapshot(job.snapshot, result.tiles);
      result.mesh_ms = std::chrono::duration<float, std::milli>(
          std::chrono::steady_clock::now() - mesh_start).count();
      for (const CpuMeshData& tile : result.tiles) {
        result.vertex_count += static_cast<std::uint32_t>(tile.vertices.size());
        result.index_count += static_cast<std::uint32_t>(tile.indices.size());
      }
      {
        std::lock_guard<std::mutex> lock(mutex_);
        auto published = completed_.find(address);
        if (published == completed_.end()) {
          published = completed_.emplace(address, Result{}).first;
        }
        Result& slot = published->second;
        if (result.revision == revisions_[address]) {
          slot.ready = true;
          slot.revision = result.revision;
          slot.mesh_ms = result.mesh_ms;
          slot.vertex_count = result.vertex_count;
          slot.index_count = result.index_count;
          slot.tiles.swap(result.tiles);
        } else {
          // A newer request owns the next build for this chunk. Return the
          // completed stale buffers to the slot so that build can reuse them.
          if (!slot.ready && slot.tiles.empty()) slot.tiles.swap(result.tiles);
          ++stale_discarded_;
        }
      }
    }
  }

  std::unique_ptr<Job[]> jobs_;
  std::size_t queue_count_ = 0;
  float origin_x_ = 0.0f;
  float origin_z_ = 0.0f;
  RevisionBook revisions_;
  ResultBook completed_;
  std::uint64_t coalesced_ = 0;
  std::uint64_t stale_discarded_ = 0;
  mutable std::mutex mutex_;
  std::condition_variable cv_;
  bool stopping_ = false;
  std::thread worker_;
};

}  // namespace voxel
