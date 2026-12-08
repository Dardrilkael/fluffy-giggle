#include "terrain_import.hpp"

#include "terrain_mapping.hpp"

#include <cstddef>
#include <cstdint>
#include <exception>
#include <string>
#include <utility>

namespace voxel {
namespace {

using ws::rgba_terrain_core::Voxel;
using ws::rgba_terrain_core::VoxelKind;
using ws::rgba_terrain_core::VoxelVolume;

[[nodiscard]] ws::core::unexpected<ws::core::Error> import_error(
    TerrainImportError code, std::string message) {
  return ws::core::fail(static_cast<std::int32_t>(code),
                        "voxel.terrain_import", std::move(message));
}

}  // namespace

ws::core::Result<TerrainImportReport> import_terrain_volume(
    World& world, const VoxelVolume& volume) {
  if (volume.width != static_cast<std::size_t>(kSeedSizeX) ||
      volume.depth != static_cast<std::size_t>(kSeedSizeZ) ||
      volume.height != static_cast<std::size_t>(kChunkSizeY)) {
    return import_error(
        TerrainImportError::dimensions_mismatch,
        "terrain volume must be exactly 256x256x64; the game does not resample");
  }

  try {
    volume.validate();
  } catch (const std::exception& exception) {
    return import_error(TerrainImportError::invalid_volume, exception.what());
  }

  TerrainImportReport report;
  report.voxel_count = static_cast<std::uint64_t>(volume.voxels.size());
  report.column_count =
      static_cast<std::uint64_t>(volume.width * volume.depth);

  // Validate the complete source before clearing or changing the destination
  // world. This keeps a failed import from leaving a partially replaced world.
  for (std::size_t y = 0; y < volume.height; ++y) {
    for (std::size_t z = 0; z < volume.depth; ++z) {
      for (std::size_t x = 0; x < volume.width; ++x) {
        const Voxel& voxel = volume.at(x, y, z);
        Block block = Block::air;
        if (!terrain_mapping::map_voxel(voxel, block)) {
          const auto kind = static_cast<unsigned>(voxel.kind);
          if (voxel.kind == VoxelKind::Solid) {
            return import_error(
                TerrainImportError::unsupported_material_id,
                "unsupported solid material ID " +
                    std::to_string(voxel.material_id) + " at x=" +
                    std::to_string(x) + " y=" + std::to_string(y) +
                    " z=" + std::to_string(z));
          }
          return import_error(
              TerrainImportError::unsupported_voxel_kind,
              "unsupported voxel kind " + std::to_string(kind) +
                  " at x=" + std::to_string(x) + " y=" +
                  std::to_string(y) + " z=" + std::to_string(z));
        }
        const bool density_supported = terrain_mapping::supported_density(voxel);
        if (!density_supported) {
          return import_error(
              TerrainImportError::unsupported_density,
              "game blocks are fully occupied; unsupported density " +
                  std::to_string(voxel.density) + " at x=" +
                  std::to_string(x) + " y=" + std::to_string(y) +
                  " z=" + std::to_string(z));
        }
        ++report.block_counts[static_cast<std::size_t>(block)];
      }
    }
  }

  // The game's metadata model is column-oriented. The RGBA terrain pipeline
  // currently repeats biome and feature metadata through a whole column;
  // reject inconsistent voxel files rather than silently choosing one layer.
  for (std::size_t z = 0; z < volume.depth; ++z) {
    for (std::size_t x = 0; x < volume.width; ++x) {
      const Voxel& first = volume.at(x, 0, z);
      Biome biome = Biome::plains;
      if (!terrain_mapping::map_biome(first.biome_id, biome)) {
        return import_error(
            TerrainImportError::unsupported_biome_id,
            "unsupported biome ID " + std::to_string(first.biome_id) +
                " at x=" + std::to_string(x) + " z=" + std::to_string(z));
      }
      for (std::size_t y = 1; y < volume.height; ++y) {
        const Voxel& layer = volume.at(x, y, z);
        if (layer.biome_id != first.biome_id ||
            layer.feature_flags != first.feature_flags) {
          return import_error(
              TerrainImportError::inconsistent_column_metadata,
              "biome/feature metadata changes within column x=" +
                  std::to_string(x) + " z=" + std::to_string(z));
        }
      }
      ++report.biome_columns[static_cast<std::size_t>(biome)];
    }
  }

  // All dimensions, voxel kinds, materials and per-column metadata are now
  // known to be representable. Replace the world in its native coordinate
  // frame (X east, Y up, Z south), preserving every X/Z sample exactly.
  world.reset_empty();
  // Writes refuse an unloaded chunk, so the LOADER loads the seed region
  // explicitly before the write loop. This is the streaming contract in
  // miniature: a chunk exists because a loader decided it does, never
  // because something happened to write to it.
  for (int cz = 0; cz < kSeedChunksZ; ++cz) {
    for (int cx = 0; cx < kSeedChunksX; ++cx) {
      (void)world.load_chunk(cx, cz);
    }
  }
  for (std::size_t y = 0; y < volume.height; ++y) {
    for (std::size_t z = 0; z < volume.depth; ++z) {
      for (std::size_t x = 0; x < volume.width; ++x) {
        const Voxel& voxel = volume.at(x, y, z);
        Block block = Block::air;
        (void)terrain_mapping::map_voxel(voxel, block);  // guaranteed by the preflight pass
        (void)world.set_block(static_cast<int>(x), static_cast<int>(y),
                              static_cast<int>(z), block);
      }
    }
  }
  for (std::size_t z = 0; z < volume.depth; ++z) {
    for (std::size_t x = 0; x < volume.width; ++x) {
      const Voxel& first = volume.at(x, 0, z);
      Biome biome = Biome::plains;
      (void)terrain_mapping::map_biome(first.biome_id, biome);  // guaranteed by preflight
      (void)world.set_column_metadata(
          static_cast<int>(x), static_cast<int>(z), biome,
          first.feature_flags);
    }
  }

  return report;
}

}  // namespace voxel
