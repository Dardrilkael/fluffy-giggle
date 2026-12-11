#include "persistence/saved_chunk_source.hpp"

#include <string_view>
#include <utility>

#include <ws/jobs/errors.hpp>

namespace voxel::persistence {
namespace {

[[nodiscard]] bool is_region_error(const ws::core::Error& error,
                                   RegionError code) noexcept {
  return std::string_view{error.category} == "voxel.region" &&
         error.code == static_cast<std::int32_t>(code);
}

[[nodiscard]] bool is_not_found(const ws::core::Error& error) noexcept {
  return is_region_error(error, RegionError::not_found);
}

[[nodiscard]] bool is_recoverable(const ws::core::Error& error) noexcept {
  if (std::string_view{error.category} == "voxel.source") {
    return error.code == static_cast<std::int32_t>(
                             ChunkSourceError::incompatible_generator) ||
           error.code == static_cast<std::int32_t>(
                             ChunkSourceError::incompatible_content);
  }
  if (std::string_view{error.category} != "voxel.region") return false;
  switch (static_cast<RegionError>(error.code)) {
    case RegionError::truncated:
    case RegionError::bad_magic:
    case RegionError::unsupported_version:
    case RegionError::invalid_header:
    case RegionError::invalid_dimensions:
    case RegionError::invalid_directory:
    case RegionError::invalid_chunk:
    case RegionError::trailing_bytes:
      return true;
    case RegionError::io:
    case RegionError::not_found:
    case RegionError::temp_cleanup_failed:
    case RegionError::quarantine_failed:
    case RegionError::recovery_activate_failed:
      return false;
  }
  return false;
}

[[nodiscard]] ws::core::Status check_identity(
    const Chunk& chunk, const WorldIdentity& identity) {
  if (chunk.generator_version != identity.generator_version) {
    return ws::core::fail(
        static_cast<std::int32_t>(ChunkSourceError::incompatible_generator),
        "voxel.source",
        "saved chunk generator version is incompatible; migration is required");
  }
  if (chunk.content_version != identity.content_version) {
    return ws::core::fail(
        static_cast<std::int32_t>(ChunkSourceError::incompatible_content),
        "voxel.source",
        "saved chunk content version is incompatible; migration is required");
  }
  return {};
}

}  // namespace

std::string world_root(std::uint32_t seed) {
  return "saves/seed-" + std::to_string(seed);
}

std::string world_region_root(std::uint32_t seed) {
  return world_root(seed) + "/regions";
}

std::string world_session_path(std::uint32_t seed) {
  return world_root(seed) + "/session.json";
}

void complete_chunk_save(Chunk& chunk,
                         std::uint64_t snapshot_revision) noexcept {
  if (snapshot_revision > chunk.saved_revision) {
    chunk.saved_revision = snapshot_revision;
  }
  if (chunk.edit_revision == snapshot_revision) {
    chunk.state.clear_dirty(ws::world::DirtyFlag::kSave);
  }
}

SavedChunkSource::SavedChunkSource(ws::settings::FileSystem& files,
                                   std::string root, WorldIdentity identity,
                                   RecoveryHandler recovery)
    : store_(files, std::move(root)),
      identity_(identity),
      recovery_(std::move(recovery)) {}

ws::core::Result<ChunkLoad> SavedChunkSource::load_or_generate(
    ws::world::ChunkCoord coord, const ws::jobs::CancelToken& cancel,
    const ChunkGenerator& generator) const {
  if (cancel.cancelled()) return ws::jobs::fail(ws::jobs::JobError::cancelled);
  auto saved = load_saved(coord);
  if (saved) {
    if (cancel.cancelled()) {
      return ws::jobs::fail(ws::jobs::JobError::cancelled);
    }
    return ChunkLoad{std::move(*saved), ChunkOrigin::saved};
  }
  const bool missing = is_not_found(saved.error());
  if (!missing && (!recovery_ || !is_recoverable(saved.error()))) {
    return ws::core::unexpected<ws::core::Error>(std::move(saved.error()));
  }
  const ws::core::Error damaged_error = saved.error();
  if (cancel.cancelled()) return ws::jobs::fail(ws::jobs::JobError::cancelled);
  auto generated = generator(coord, cancel);
  if (!generated) {
    return ws::core::unexpected<ws::core::Error>(std::move(generated.error()));
  }
  if (!missing) {
    const auto compatible = check_identity(*generated, identity_);
    if (!compatible) {
      return ws::core::unexpected<ws::core::Error>(compatible.error());
    }
    const auto recovered = recovery_(*generated, damaged_error);
    if (!recovered) {
      return ws::core::unexpected<ws::core::Error>(recovered.error());
    }
    if (cancel.cancelled()) {
      return ws::jobs::fail(ws::jobs::JobError::cancelled);
    }
    // The disk handler returns exactly what it committed and reloaded. Keeping
    // this owned copy avoids a second streamer-side read racing another chunk's
    // atomic quarantine/activation sequence in the same region.
    return ChunkLoad{std::move(*recovered), ChunkOrigin::generated};
  }
  return ChunkLoad{std::move(*generated), ChunkOrigin::generated};
}

ws::core::Result<Chunk> SavedChunkSource::load_saved(
    ws::world::ChunkCoord coord) const {
  auto loaded = store_.load_chunk(coord);
  if (!loaded) return loaded;
  const auto compatible = check_identity(*loaded, identity_);
  if (!compatible) {
    return ws::core::unexpected<ws::core::Error>(compatible.error());
  }
  return loaded;
}

ws::core::Status SavedChunkSource::save_chunk(Chunk& chunk) {
  const auto compatible = check_identity(chunk, identity_);
  if (!compatible) return compatible;
  if (!chunk.state.is_dirty(ws::world::DirtyFlag::kSave)) return {};

  const std::uint64_t snapshot_revision = chunk.edit_revision;
  const auto saved = save_snapshot(chunk);
  if (!saved) return saved;
  complete_chunk_save(chunk, snapshot_revision);
  return {};
}

ws::core::Status SavedChunkSource::save_snapshot(const Chunk& chunk) {
  const auto compatible = check_identity(chunk, identity_);
  if (!compatible) return compatible;
  return store_.save_chunk(chunk);
}

ws::core::Result<RegionRecovery> SavedChunkSource::recover_snapshot(
    const Chunk& replacement) {
  const auto compatible = check_identity(replacement, identity_);
  if (!compatible) {
    return ws::core::unexpected<ws::core::Error>(compatible.error());
  }

  // Two streamer workers may discover damage in one region together. Their
  // disk jobs are serialized here; the later job must not quarantine and
  // replace the healthy result that the earlier one just committed.
  auto current = load_saved(replacement.coord);
  if (current) return RegionRecovery{};
  if (is_region_error(current.error(), RegionError::io)) {
    return ws::core::unexpected<ws::core::Error>(std::move(current.error()));
  }
  return store_.recover_chunk(replacement);
}

}  // namespace voxel::persistence
