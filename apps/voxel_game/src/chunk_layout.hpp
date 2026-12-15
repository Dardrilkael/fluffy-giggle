// apps/voxel_game - the one compile-time chunk layout definition.
//
// X/Z remain the storage directory's horizontal address. SectionCoord adds
// the vertical address used by storage lookup, mesh jobs and draw culling.
// D5: a 128-block world column contains two independently meshed 64-block
// sections; terrain generation and eviction remain column-granular.

#pragma once

#include <array>
#include <compare>

#include <ws/world/coords.hpp>

namespace voxel {

struct ChunkLayout {
  int x = 16;
  int y = 64;
  int z = 16;

  [[nodiscard]] constexpr int blocks() const noexcept { return x * y * z; }
  [[nodiscard]] constexpr int index(int bx, int by, int bz) const noexcept {
    return bx + bz * x + by * (x * z);
  }
};

inline constexpr ChunkLayout kChunkLayout{};
inline constexpr int kChunkSizeX = kChunkLayout.x;
inline constexpr int kChunkSizeY = kChunkLayout.y;
inline constexpr int kChunkSizeZ = kChunkLayout.z;
inline constexpr int kBlocksPerChunk = kChunkLayout.blocks();
inline constexpr int kWorldHeight = 128;
static_assert(kWorldHeight % kChunkSizeY == 0);
inline constexpr int kVerticalSections = kWorldHeight / kChunkSizeY;
inline constexpr int kBlocksPerColumn = kBlocksPerChunk * kVerticalSections;

template <int SizeY>
[[nodiscard]] constexpr int block_index_for(int x, int y, int z) noexcept {
  static_assert(SizeY > 0);
  return kChunkLayout.x * kChunkLayout.z * y + kChunkLayout.x * z + x;
}

[[nodiscard]] inline constexpr int block_index(int x, int y, int z) noexcept {
  return kChunkLayout.index(x, y, z);
}

// Column storage is section-major. World/block access first decomposes Y;
// direct section meshing still uses block_index with a section-local Y.
[[nodiscard]] inline constexpr int column_block_index(
    int x, int y, int z) noexcept {
  return (y / kChunkSizeY) * kBlocksPerChunk +
         block_index(x, y % kChunkSizeY, z);
}

struct SectionCoord {
  int x = 0;
  int y = 0;
  int z = 0;
  [[nodiscard]] auto operator<=>(const SectionCoord&) const = default;
};

// Minimum render-space corner of a section. game_to_render is (x,-y,-z), so
// increasing game Y/Z move toward this corner from the section's high edge.
// Packed vertices and their draw translation share this one origin; bounds
// and both mesh shaders can therefore use the ordinary origin + local rule.
[[nodiscard]] constexpr std::array<float, 3> section_render_min(
    SectionCoord section) noexcept {
  return {static_cast<float>(section.x * kChunkSizeX),
          static_cast<float>(-section.y * kChunkSizeY - kChunkSizeY),
          static_cast<float>(-section.z * kChunkSizeZ - kChunkSizeZ)};
}

struct SectionCell {
  SectionCoord section{};
  int x = 0;
  int y = 0;
  int z = 0;
};

[[nodiscard]] inline constexpr SectionCell section_of(
    int x, int y, int z, ChunkLayout layout) noexcept {
  return {{ws::world::floor_div(x, layout.x),
           ws::world::floor_div(y, layout.y),
           ws::world::floor_div(z, layout.z)},
          ws::world::floor_mod(x, layout.x),
          ws::world::floor_mod(y, layout.y),
          ws::world::floor_mod(z, layout.z)};
}

}  // namespace voxel
