#pragma once
#include <ws/rgba_terrain_core/rgba_terrain.hpp>
#include <cstdint>
#include <string>
namespace ws::rgba_terrain_core {
// Small strict key=value sidecar format. Unknown keys and invalid roles are errors.
struct TerrainMetadata {
  ChannelLayout layout;
  TerrainSettings settings;
  // Optional generated-world identity. Legacy import sidecars leave this false.
  bool has_world_identity = false;
  std::uint64_t world_seed = 0;
  std::int64_t plan_width = 0;
  std::int64_t plan_depth = 0;
  std::int64_t region_origin_x = 0;
  std::int64_t region_origin_z = 0;
  std::uint32_t generator_version = 0;
  std::string generator_identity;
};
[[nodiscard]] TerrainMetadata load_metadata(const std::string& path);
} // namespace ws::rgba_terrain_core
