#include "persistence/saved_chunk_source.hpp"

#include <string_view>
#include <utility>

#include <ws/jobs/errors.hpp>

namespace voxel::persistence {
namespace {

[[nodiscard]] bool is_not_found(const ws::core::Error& error) noexcept {
  return std::string_view{error.category} == "voxel.region" &&
         error.code == static_cast<std::int32_t>(RegionError::not_found);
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
                                   std::string root, WorldIdentity identity)
    : store_(files, std::move(root)), identity_(identity) {}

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
  if (!is_not_found(saved.error())) {
    return ws::core::unexpected<ws::core::Error>(std::move(saved.error()));
  }
  if (cancel.cancelled()) return ws::jobs::fail(ws::jobs::JobError::cancelled);
  auto generated = generator(coord, cancel);
  if (!generated) {
    return ws::core::unexpected<ws::core::Error>(std::move(generated.error()));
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

}  // namespace voxel::persistence
