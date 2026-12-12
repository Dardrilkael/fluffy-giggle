// The stable identity shared by chunk, session and world-manifest persistence.
#pragma once

#include <cstdint>

namespace voxel::persistence {

struct WorldIdentity {
  std::uint32_t seed = 0;
  std::uint32_t generator_version = 0;
  std::uint32_t content_version = 0;
};

}  // namespace voxel::persistence
