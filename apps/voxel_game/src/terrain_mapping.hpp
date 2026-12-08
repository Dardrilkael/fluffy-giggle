#pragma once

#include <cstdint>

#include <ws/rgba_terrain_core/rgba_terrain.hpp>

#include "world.hpp"

// The one app-owned translation between generic terrain IDs and game content.
// Both bounded PNG import and production chunk generation use these rules.
namespace voxel::terrain_mapping {

[[nodiscard]] inline bool map_solid_material(std::uint8_t material,
                                             Block& block) noexcept {
  // RGBA terrain v2 surface-material vocabulary. ID 5 remains a legacy stone
  // alias; IDs 6..15 were added with the expanded biome plan.
  switch (material) {
    case 1: block = Block::grass; return true;
    case 2: block = Block::dirt; return true;
    case 3: block = Block::stone; return true;
    case 4: block = Block::sand; return true;
    case 5: block = Block::stone; return true;
    case 6: block = Block::gravel; return true;
    case 7: block = Block::clay; return true;
    case 8: block = Block::snow; return true;
    case 9: block = Block::ice; return true;
    case 10: block = Block::sandstone; return true;
    case 11: block = Block::mud; return true;
    case 12: block = Block::mossy_stone; return true;
    case 13: block = Block::red_sand; return true;
    case 14: block = Block::basalt; return true;
    case 15: block = Block::peat; return true;
    default: return false;
  }
}

[[nodiscard]] inline bool map_biome(std::uint8_t biome, Biome& result) noexcept {
  // Preserve the legacy v1 meanings. Detailed v2 land biomes start at ID 8.
  switch (biome) {
    case 0: result = Biome::plains; return true;
    case 1: result = Biome::forest; return true;
    case 2: result = Biome::forest; return true;
    case 3: result = Biome::forest; return true;
    case 4: result = Biome::desert; return true;
    case 5: result = Biome::mountain; return true;
    case 6: result = Biome::forest; return true;
    case 7: result = Biome::mountain; return true;
    default:
      if (biome < 8 || biome > 27) return false;
      result = static_cast<Biome>(biome - 4);
      return true;
  }
}

[[nodiscard]] inline bool map_voxel(
    const ws::rgba_terrain_core::Voxel& voxel, Block& block) noexcept {
  using ws::rgba_terrain_core::VoxelKind;
  switch (voxel.kind) {
    case VoxelKind::Air:
      block = Block::air;
      return true;
    case VoxelKind::Water:
      block = Block::water;
      return true;
    case VoxelKind::Solid:
      return map_solid_material(voxel.material_id, block);
  }
  return false;
}

[[nodiscard]] inline bool supported_density(
    const ws::rgba_terrain_core::Voxel& voxel) noexcept {
  using ws::rgba_terrain_core::VoxelKind;
  return (voxel.kind == VoxelKind::Air && voxel.density == 0) ||
      ((voxel.kind == VoxelKind::Solid || voxel.kind == VoxelKind::Water) &&
       voxel.density == 255);
}

}  // namespace voxel::terrain_mapping
