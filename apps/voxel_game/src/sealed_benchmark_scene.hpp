// Fixed enclosed scene for occlusion correctness and A/B captures. The rest
// of the compatibility world remains resident, so a successful flood removes
// real geometry while the sealed room supplies an exact rendering oracle.
#pragma once

#include "player.hpp"
#include "world.hpp"

namespace voxel::bench {

inline constexpr SectionCoord kSealedSection{8, 0, 8};
inline constexpr int kSealedX = 136;
inline constexpr int kSealedY = 32;
inline constexpr int kSealedZ = 136;

inline void make_sealed_scene(World& world) {
  const int ox = kSealedSection.x * kChunkSizeX;
  const int oy = kSealedSection.y * kChunkSizeY;
  const int oz = kSealedSection.z * kChunkSizeZ;
  for (int y = 0; y < kChunkSizeY; ++y)
    for (int z = 0; z < kChunkSizeZ; ++z)
      for (int x = 0; x < kChunkSizeX; ++x)
        (void)world.set_block(ox + x, oy + y, oz + z, Block::stone);
  for (int y = kSealedY - 1; y <= kSealedY + 1; ++y)
    for (int z = kSealedZ - 1; z <= kSealedZ + 1; ++z)
      for (int x = kSealedX - 1; x <= kSealedX + 1; ++x)
        (void)world.set_block(x, y, z, Block::air);
}

[[nodiscard]] inline bool spawn_sealed_player(Player& player) {
  return player.spawn({
      static_cast<float>(kSealedX) + 0.5f,
      static_cast<float>(kSealedY - 1) + player.tuning_half_height(),
      static_cast<float>(kSealedZ) + 0.5f});
}

}  // namespace voxel::bench
