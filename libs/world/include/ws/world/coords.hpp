#pragma once

// ws::world - the coordinate vocabulary every chunk-addressed structure
// shares.
//
// The one subtlety this header exists for: C++ integer division truncates
// toward zero, so (-1) / 16 == 0 and (-1) % 16 == -15. A negative world
// position would therefore land in the WRONG chunk, at an offset outside
// its own span. Every mapping below goes through floor_div/floor_mod,
// which round toward negative infinity, so -1 belongs to chunk -1 at
// local offset 15.
//
// The fixed 256x256 world never meets this: its bounds checks reject a
// negative coordinate before the division runs, which is why plain / and
// % survive there. A streaming world has no such wall (the player walks
// west of x=0), so anything new that addresses chunks uses these.

#include <cstdint>

namespace ws::world {

// A chunk address, in chunk units. Y is deliberately absent: a chunk is a
// full-height column here (16x64x16), so (x, z) identifies it completely.
// That is a property of the current layout, not a limit of the type -
// vertical chunking (roadmap item, decide by benchmark) would add a y.
struct ChunkCoord {
  std::int32_t x = 0;
  std::int32_t z = 0;

  friend constexpr bool operator==(const ChunkCoord&,
                                   const ChunkCoord&) = default;
  friend constexpr bool operator!=(const ChunkCoord&,
                                   const ChunkCoord&) = default;
};

// One cell, decomposed into its chunk and its chunk-local offset. The
// local offsets are always in [0, chunk_size) on x/z by construction; y
// passes through unchanged because chunks span the column height.
struct BlockCoord {
  std::int32_t x = 0;
  std::int32_t y = 0;
  std::int32_t z = 0;
  ChunkCoord chunk{};

  friend constexpr bool operator==(const BlockCoord&,
                                   const BlockCoord&) = default;
  friend constexpr bool operator!=(const BlockCoord&,
                                   const BlockCoord&) = default;
};

// Division rounded toward negative infinity. divisor must be > 0 (every
// chunk size is); a non-positive divisor is a caller bug.
[[nodiscard]] constexpr std::int32_t floor_div(std::int32_t value,
                                               std::int32_t divisor) noexcept {
  const std::int32_t quotient = value / divisor;
  return (value % divisor < 0) ? quotient - 1 : quotient;
}

// The matching remainder, always in [0, divisor) for a positive divisor.
[[nodiscard]] constexpr std::int32_t floor_mod(std::int32_t value,
                                               std::int32_t divisor) noexcept {
  const std::int32_t remainder = value % divisor;
  return (remainder < 0) ? remainder + divisor : remainder;
}

// The chunk a world-space column position falls in.
[[nodiscard]] constexpr ChunkCoord chunk_of(std::int32_t world_x,
                                            std::int32_t world_z,
                                            std::int32_t chunk_size_x,
                                            std::int32_t chunk_size_z) noexcept {
  return ChunkCoord{floor_div(world_x, chunk_size_x),
                    floor_div(world_z, chunk_size_z)};
}

// The full decomposition of a world-space cell into chunk + local offset.
[[nodiscard]] constexpr BlockCoord block_of(std::int32_t world_x,
                                            std::int32_t world_y,
                                            std::int32_t world_z,
                                            std::int32_t chunk_size_x,
                                            std::int32_t chunk_size_z) noexcept {
  BlockCoord out{};
  out.chunk = chunk_of(world_x, world_z, chunk_size_x, chunk_size_z);
  out.x = floor_mod(world_x, chunk_size_x);
  out.y = world_y;
  out.z = floor_mod(world_z, chunk_size_z);
  return out;
}

// The inverse pair: a decomposed cell back to world space. Together they
// make the mapping a round trip, which is what the coords test pins.
[[nodiscard]] constexpr std::int32_t world_x_of(const BlockCoord& cell,
                                                std::int32_t chunk_size_x) noexcept {
  return cell.chunk.x * chunk_size_x + cell.x;
}

[[nodiscard]] constexpr std::int32_t world_z_of(const BlockCoord& cell,
                                                std::int32_t chunk_size_z) noexcept {
  return cell.chunk.z * chunk_size_z + cell.z;
}

}  // namespace ws::world