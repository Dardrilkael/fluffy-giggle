// Legacy seed-derived save locations. Managed worlds use WorldEntry::path;
// these paths remain for compatibility imports and deterministic benchmarks.
#pragma once

#include <cstdint>
#include <string>

namespace voxel::persistence {

[[nodiscard]] inline std::string legacy_world_directory(std::uint32_t seed) {
  return "seed-" + std::to_string(seed);
}

[[nodiscard]] inline std::string world_root(std::uint32_t seed) {
  return "saves/" + legacy_world_directory(seed);
}

[[nodiscard]] inline std::string world_region_root(std::uint32_t seed) {
  return world_root(seed) + "/regions";
}

[[nodiscard]] inline std::string world_session_path(std::uint32_t seed) {
  return world_root(seed) + "/session.json";
}

}  // namespace voxel::persistence
