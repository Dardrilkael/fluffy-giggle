// T3.3: saved-first acquisition and revision-safe, edited-only chunk saving.
// Calls may block on FileSystem and therefore belong on a worker, never in the
// frame loop. T3.4 owns asynchronous save scheduling and its bounded queues.
// T3.5's optional recovery handler delegates damaged-file replacement to that
// same dedicated disk worker; without it, corrupt data remains a hard error.
#pragma once

#include <cstdint>
#include <functional>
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
  // Called only after an immutable replacement has been generated. The handler
  // must commit and reload the durable chunk on the save service's disk worker;
  // returning that owned copy avoids racing a later region replacement.
  using RecoveryHandler = std::function<ws::core::Result<Chunk>(
      const Chunk& replacement, const ws::core::Error& damaged_error)>;

  SavedChunkSource(ws::settings::FileSystem& files, std::string root,
                   WorldIdentity identity, RecoveryHandler recovery = {});

  // Only RegionError::not_found generates unconditionally. With no recovery
  // handler, corruption and version mismatches remain errors. With one, valid
  // replacements are generated on the streaming worker, committed on the disk
  // worker and only then returned for owner adoption. I/O failures never heal.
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

  // Disk-worker recovery primitive. A compatible target installed by a racing
  // recovery wins and produces replaced=false; otherwise the immutable
  // replacement is encoded and the original region is quarantined before the
  // recovered region activates. No owner revision/lifecycle is touched.
  [[nodiscard]] ws::core::Result<RegionRecovery> recover_snapshot(
      const Chunk& replacement);

  [[nodiscard]] const WorldIdentity& identity() const noexcept {
    return identity_;
  }

 private:
  RegionStore store_;
  WorldIdentity identity_{};
  RecoveryHandler recovery_;
};

}  // namespace voxel::persistence
