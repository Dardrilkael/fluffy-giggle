// T3.3: saved-first acquisition and revision-safe, edited-only chunk saving.
// Calls may block on FileSystem and therefore belong on a worker, never in the
// frame loop. T3.4 owns asynchronous save scheduling and its bounded queues.
#pragma once

#include <cstdint>
#include <string>

#include <ws/core/result.hpp>

#include "chunk_source.hpp"
#include "persistence/region_store.hpp"

namespace voxel::persistence {

// The seed selects the world root; the version pair is also present in every
// VXCH record. There is no implicit migration between either version value.
struct WorldIdentity {
  std::uint32_t seed = 0;
  std::uint32_t generator_version = 0;
  std::uint32_t content_version = 0;
};

enum class ChunkSourceError : std::int32_t {
  incompatible_generator = 1,
  incompatible_content = 2,
};

// The default root is relative to the process working directory, matching the
// existing preview files. World management/path selection arrives in T3.7.
[[nodiscard]] std::string world_root(std::uint32_t seed);
[[nodiscard]] std::string world_region_root(std::uint32_t seed);
[[nodiscard]] std::string world_session_path(std::uint32_t seed);

// A successful durable write advances saved_revision to the snapshot revision.
// Only an unchanged edit_revision loses kSave; a newer edit remains dirty.
void complete_chunk_save(Chunk& chunk, std::uint64_t snapshot_revision) noexcept;

class SavedChunkSource {
 public:
  SavedChunkSource(ws::settings::FileSystem& files, std::string root,
                   WorldIdentity identity);

  // Only RegionError::not_found permits generation. Corruption, I/O errors and
  // version mismatches propagate unchanged and can never silently regenerate.
  [[nodiscard]] ws::core::Result<ChunkLoad> load_or_generate(
      ws::world::ChunkCoord coord, const ws::jobs::CancelToken& cancel,
      const ChunkGenerator& generator) const;

  [[nodiscard]] ws::core::Result<Chunk> load_saved(
      ws::world::ChunkCoord coord) const;

  // Save-clean chunks are a no-op. This synchronous primitive is intended for
  // focused tests; callers must not invoke it on the frame thread.
  [[nodiscard]] ws::core::Status save_chunk(Chunk& chunk);

  // T3.4's disk-worker primitive. The immutable owner-thread snapshot is never
  // revision-acknowledged here; completion returns to the owner thread instead.
  [[nodiscard]] ws::core::Status save_snapshot(const Chunk& chunk);

  [[nodiscard]] const WorldIdentity& identity() const noexcept {
    return identity_;
  }

 private:
  RegionStore store_;
  WorldIdentity identity_{};
};

}  // namespace voxel::persistence
