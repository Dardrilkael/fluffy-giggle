#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <cstdint>

#include <ws/world/coords.hpp>

namespace {
constexpr std::int32_t kChunkX = 16;
constexpr std::int32_t kChunkZ = 16;
}  // namespace

TEST_CASE("coords: floor division and modulus round toward negative infinity") {
  CHECK(ws::world::floor_div(0, 16) == 0);
  CHECK(ws::world::floor_div(15, 16) == 0);
  CHECK(ws::world::floor_div(16, 16) == 1);
  CHECK(ws::world::floor_div(-1, 16) == -1);
  CHECK(ws::world::floor_div(-16, 16) == -1);
  CHECK(ws::world::floor_div(-17, 16) == -2);

  CHECK(ws::world::floor_mod(0, 16) == 0);
  CHECK(ws::world::floor_mod(15, 16) == 15);
  CHECK(ws::world::floor_mod(16, 16) == 0);
  CHECK(ws::world::floor_mod(-1, 16) == 15);
  CHECK(ws::world::floor_mod(-16, 16) == 0);
  CHECK(ws::world::floor_mod(-17, 16) == 15);
}

TEST_CASE("coords: the truncating division plain integers would get wrong") {
  // The pair that motivates this header: with raw / and %, world x = -1
  // lands in chunk 0 at local x = -15 - outside that chunk's span.
  CHECK((-1 / 16) != ws::world::floor_div(-1, 16));
  CHECK((-1 % 16) != ws::world::floor_mod(-1, 16));
  CHECK(ws::world::chunk_of(-1, 0, kChunkX, kChunkZ) == ws::world::ChunkCoord{-1, 0});
  CHECK(ws::world::block_of(-1, 3, -17, kChunkX, kChunkZ).x == 15);
  CHECK(ws::world::block_of(-1, 3, -17, kChunkX, kChunkZ).z == 15);
}

TEST_CASE("coords: positive and negative positions decompose the same way") {
  CHECK(ws::world::chunk_of(0, 0, kChunkX, kChunkZ) == ws::world::ChunkCoord{0, 0});
  CHECK(ws::world::chunk_of(16, 32, kChunkX, kChunkZ) ==
        ws::world::ChunkCoord{1, 2});
  CHECK(ws::world::chunk_of(-16, -32, kChunkX, kChunkZ) ==
        ws::world::ChunkCoord{-1, -2});

  const auto cell = ws::world::block_of(35, 12, -4, kChunkX, kChunkZ);
  CHECK(cell == ws::world::BlockCoord{3, 12, 12, ws::world::ChunkCoord{2, -1}});
}

TEST_CASE("coords: block_of and world_*_of are a round trip") {
  constexpr int kSamples[][3] = {{0, 0, 0},   {35, 12, -4},  {-1, 3, -17},
                                 {-16, 5, -32}, {255, 63, 255}, {17, 0, -16}};
  for (const auto& sample : kSamples) {
    const auto world_x = sample[0];
    const auto world_y = sample[1];
    const auto world_z = sample[2];
    const auto cell = ws::world::block_of(world_x, world_y, world_z,
                                          kChunkX, kChunkZ);
    CHECK(ws::world::world_x_of(cell, kChunkX) == world_x);
    CHECK(ws::world::world_z_of(cell, kChunkZ) == world_z);
    CHECK(cell.x >= 0);
    CHECK(cell.x < kChunkX);
    CHECK(cell.z >= 0);
    CHECK(cell.z < kChunkZ);
  }
}

TEST_CASE("coords: the fixed world's bounds-rejected negatives never reach a division") {
  // Guard the property the moved ChunkedGrid3D relies on: it is safe only
  // because its bounds checks run BEFORE the truncating division. Anything
  // that addresses chunks through these helpers has no such requirement.
  const auto cell = ws::world::block_of(-33, 7, -1, kChunkX, kChunkZ);
  CHECK(cell.chunk == ws::world::ChunkCoord{-3, -1});
  CHECK(cell.x == 15);
  CHECK(cell.z == 15);
}