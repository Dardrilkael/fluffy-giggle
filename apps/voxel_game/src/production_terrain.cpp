#include "production_terrain.hpp"

#include <exception>
#include <string>
#include <utility>

#include <ws/jobs/errors.hpp>

#include "terrain_mapping.hpp"

namespace voxel {
namespace {

enum class ProductionTerrainError : std::int32_t {
  outside_plan = 1,
  invalid_sampler = 2,
  sampling_failed = 3,
  invalid_volume = 4,
  unsupported_material = 5,
  unsupported_density = 6,
  unsupported_biome = 7,
  inconsistent_column = 8,
};

[[nodiscard]] ws::core::unexpected<ws::core::Error> terrain_error(
    ProductionTerrainError code, std::string message) {
  return ws::core::fail(static_cast<std::int32_t>(code),
                        "voxel.production_terrain", std::move(message));
}

}  // namespace

bool production_plan_contains(ws::world::ChunkCoord address) noexcept {
  const std::int64_t game_x =
      static_cast<std::int64_t>(address.x) * kChunkSizeX;
  const std::int64_t game_z =
      static_cast<std::int64_t>(address.z) * kChunkSizeZ;
  const std::int64_t x = terrain_world_profile::plan_x(game_x);
  const std::int64_t z = terrain_world_profile::plan_z(game_z);
  return x >= 0 && z >= 0 &&
         x + kChunkSizeX <= terrain_world_profile::kProductionWidth &&
         z + kChunkSizeZ <= terrain_world_profile::kProductionDepth;
}

ProductionTerrainGenerator::ProductionTerrainGenerator(
    std::shared_ptr<const ws::rgba_terrain_core::WorldSampler> sampler,
    ws::rgba_terrain_core::TerrainSettings settings,
    ws::rgba_terrain_core::ChannelLayout layout)
    : sampler_(std::move(sampler)),
      settings_(std::move(settings)),
      layout_(std::move(layout)) {}

ws::core::Result<Chunk> ProductionTerrainGenerator::generate(
    ws::world::ChunkCoord address, const ws::jobs::CancelToken& cancel) const {
  if (cancel.cancelled()) return ws::jobs::fail(ws::jobs::JobError::cancelled);
  if (!sampler_) {
    return terrain_error(ProductionTerrainError::invalid_sampler,
                         "production terrain requires a world sampler");
  }
  if (!production_plan_contains(address)) {
    return terrain_error(ProductionTerrainError::outside_plan,
                         "chunk lies outside the finite production plan");
  }

  try {
    const std::int64_t game_x =
        static_cast<std::int64_t>(address.x) * kChunkSizeX;
    const std::int64_t game_z =
        static_cast<std::int64_t>(address.z) * kChunkSizeZ;
    ws::rgba_terrain_core::WorldDataMapImages maps;
    (void)sampler_->generate_rgba_region(
        terrain_world_profile::plan_x(game_x),
        terrain_world_profile::plan_z(game_z), kChunkSizeX, kChunkSizeZ,
        settings_, nullptr, nullptr, &maps);
    if (cancel.cancelled()) {
      return ws::jobs::fail(ws::jobs::JobError::cancelled);
    }

    const auto volume = ws::rgba_terrain_core::generate_voxel_volume(
        maps, settings_);
    if (volume.width != static_cast<std::size_t>(kChunkSizeX) ||
        volume.depth != static_cast<std::size_t>(kChunkSizeZ) ||
        volume.height != static_cast<std::size_t>(kWorldHeight)) {
      return terrain_error(ProductionTerrainError::invalid_volume,
                           "sampler produced unexpected chunk dimensions");
    }
    volume.validate();

    Chunk chunk(address);
    for (std::size_t z = 0; z < volume.depth; ++z) {
      if (cancel.cancelled()) {
        return ws::jobs::fail(ws::jobs::JobError::cancelled);
      }
      for (std::size_t x = 0; x < volume.width; ++x) {
        const auto& first = volume.at(x, 0, z);
        Biome biome = Biome::plains;
        if (!terrain_mapping::map_biome(first.biome_id, biome)) {
          return terrain_error(
              ProductionTerrainError::unsupported_biome,
              "unsupported biome ID " + std::to_string(first.biome_id));
        }
        chunk.columns[x + z * volume.width] = {biome, first.feature_flags};
        for (std::size_t y = 0; y < volume.height; ++y) {
          const auto& voxel = volume.at(x, y, z);
          if (voxel.biome_id != first.biome_id ||
              voxel.feature_flags != first.feature_flags) {
            return terrain_error(ProductionTerrainError::inconsistent_column,
                                 "column biome/feature metadata is inconsistent");
          }
          if (!terrain_mapping::supported_density(voxel)) {
            return terrain_error(ProductionTerrainError::unsupported_density,
                                 "game blocks require full or empty density");
          }
          Block block = Block::air;
          if (!terrain_mapping::map_voxel(voxel, block)) {
            return terrain_error(
                voxel.kind == ws::rgba_terrain_core::VoxelKind::Solid
                    ? ProductionTerrainError::unsupported_material
                    : ProductionTerrainError::invalid_volume,
                voxel.kind == ws::rgba_terrain_core::VoxelKind::Solid
                    ? "unsupported solid material ID " +
                          std::to_string(voxel.material_id)
                    : "unsupported voxel kind");
          }
          chunk.blocks[static_cast<std::size_t>(column_block_index(
              static_cast<int>(x), static_cast<int>(y), static_cast<int>(z)))] =
              block;
        }
      }
    }
    if (cancel.cancelled()) {
      return ws::jobs::fail(ws::jobs::JobError::cancelled);
    }
    chunk.state.lifecycle = ws::world::ChunkLifecycle::kGenerating;
    return ws::core::Result<Chunk>{std::move(chunk)};
  } catch (const std::exception& exception) {
    return terrain_error(ProductionTerrainError::sampling_failed,
                         exception.what());
  } catch (...) {
    return terrain_error(ProductionTerrainError::sampling_failed,
                         "unknown production terrain generation failure");
  }
}

std::shared_ptr<const ws::rgba_terrain_core::WorldSampler>
make_production_sampler(std::uint32_t seed) {
  return std::make_shared<const ws::rgba_terrain_core::WorldSampler>(
      terrain_world_profile::make_production_plan(seed));
}

}  // namespace voxel
