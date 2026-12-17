// Owner-thread chunk streaming over the application's shared ws::jobs pool.
// The absent/requested/generating records live here; a completed Chunk moves
// into World only after the worker has released it. Generation, completion
// integration and eviction each have an independent per-update budget.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>

#include <ws/jobs/job_system.hpp>
#include <ws/world/chunk_directory.hpp>
#include <ws/world/chunk_lifecycle.hpp>

#include "chunk_source.hpp"

namespace voxel {

class ChunkStreamer {
 public:
  struct Config {
    // Chebyshev distances in chunks. keep_radius is the hysteresis band:
    // requests start inside view_radius and are cancelled/evicted only after
    // leaving keep_radius. A smaller keep radius is raised to view_radius.
    int view_radius = 8;
    int keep_radius = 10;
    std::size_t max_requests_per_update = 2;
    std::size_t max_completions_per_update = 2;
    std::size_t max_unloads_per_update = 2;
    std::size_t max_in_flight = 16;
  };

  using Generator = ChunkGenerator;
  using Source = ChunkLoader;
  // Called immediately before World::unload_chunk. The renderer uses this to
  // cancel/forget meshing and destroy every GPU mesh for the address.
  using UnloadCallback = std::function<void(int, int)>;
  // Finite generators reject addresses here, before a job is allocated.
  using AdmissionPredicate = std::function<bool(ws::world::ChunkCoord)>;

  struct Stats {
    std::size_t in_flight = 0;
    std::size_t unsaved_outside = 0;
    std::uint64_t requests = 0;
    std::uint64_t completions = 0;
    std::uint64_t saved_loads = 0;
    std::uint64_t generated_chunks = 0;
    std::uint64_t cancellations = 0;
    std::uint64_t failures = 0;
    std::uint64_t discards = 0;
    std::uint64_t unloads = 0;
  };

  ChunkStreamer(ws::jobs::JobSystem& jobs, Generator generator,
                Config config, UnloadCallback on_unload = {});
  ChunkStreamer(ws::jobs::JobSystem& jobs, Generator generator);
  ~ChunkStreamer();

  ChunkStreamer(const ChunkStreamer&) = delete;
  ChunkStreamer& operator=(const ChunkStreamer&) = delete;

  void set_config(Config config) noexcept;
  // Owner-thread-only generator swap: joins old generation work before a new
  // world can admit jobs. World contents are deliberately left to the caller.
  void reset_generator(Generator generator,
                       AdmissionPredicate admission = {});
  // Saved-first sources use the same bounded requests, cancellation and owner
  // integration as generation-only streaming. Source I/O runs inside the job.
  void reset_source(Source source, AdmissionPredicate admission = {});
  void set_unload_callback(UnloadCallback on_unload) {
    on_unload_ = std::move(on_unload);
  }

  // One owner-thread streaming pass. Order is deliberate: cancel work that
  // left the keep band, adopt a bounded number of Results, admit nearest
  // missing chunks, then evict a bounded number of farthest settled chunks.
  // A chunk with unsaved content is never evicted. Existing World chunks win
  // over a late generation Result, so another loader can never be overwritten.
  void update(World& world, float focus_x, float focus_z);

  // Shutdown is owner-thread-only, like JobHandle::wait. It cancels and joins
  // every owned generation job but does not unload the World or fire callbacks.
  void clear();

  [[nodiscard]] Stats stats() const noexcept;
  [[nodiscard]] const Config& config() const noexcept { return config_; }

 private:
  struct Request {
    ws::world::ChunkLifecycle lifecycle = ws::world::ChunkLifecycle::kAbsent;
    ws::jobs::JobHandle<ChunkLoad> job{};
  };
  using RequestBook = std::map<ws::world::ChunkCoord, Request,
                               ws::world::ChunkAddressLess>;

  [[nodiscard]] int distance(ws::world::ChunkCoord address,
                             ws::world::ChunkCoord focus) const noexcept;
  void cancel_outside(ws::world::ChunkCoord focus);
  void integrate_completed(World& world, ws::world::ChunkCoord focus);
  void admit(World& world, ws::world::ChunkCoord focus);
  void evict(World& world, ws::world::ChunkCoord focus);

  ws::jobs::JobSystem& jobs_;
  Source source_;
  AdmissionPredicate admission_;
  Config config_{};
  UnloadCallback on_unload_;
  RequestBook requests_;
  std::uint64_t requests_submitted_ = 0;
  std::uint64_t completions_ = 0;
  std::uint64_t saved_loads_ = 0;
  std::uint64_t generated_chunks_ = 0;
  std::uint64_t cancellations_ = 0;
  std::uint64_t failures_ = 0;
  std::uint64_t discards_ = 0;
  std::uint64_t unloads_ = 0;
  std::size_t unsaved_outside_ = 0;
};

}  // namespace voxel
