// No DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN here - test_coords.cpp owns
// doctest's main for the ws::world suite.
#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <ws/world/chunk_directory.hpp>

namespace {

// A payload that records its own life, so the tests can prove that
// unloading destroys the chunk instead of just forgetting the address.
struct CountingChunk {
  ws::world::ChunkCoord coord{};
  std::string label;
  int value = 0;

  explicit CountingChunk(ws::world::ChunkCoord address)
      : coord(address), label("unset") {
    ++constructed;
  }
  CountingChunk(const CountingChunk& other)
      : coord(other.coord), label(other.label), value(other.value) {
    ++constructed;
  }
  CountingChunk(CountingChunk&& other) noexcept
      : coord(other.coord), label(std::move(other.label)),
        value(other.value) {
    ++constructed;
  }
  CountingChunk& operator=(const CountingChunk&) = delete;
  CountingChunk& operator=(CountingChunk&&) = delete;
  ~CountingChunk() { ++destroyed; }

  static int constructed;
  static int destroyed;

  static void reset() {
    constructed = 0;
    destroyed = 0;
  }
};

int CountingChunk::constructed = 0;
int CountingChunk::destroyed = 0;

using Directory = ws::world::ChunkDirectory<CountingChunk>;

}  // namespace

TEST_CASE("chunk directory: loading creates once, finds afterwards") {
  CountingChunk::reset();
  Directory directory;

  CHECK(directory.empty());
  CHECK(directory.size() == 0u);

  CountingChunk& chunk = directory.load(ws::world::ChunkCoord{3, -2});
  CHECK(chunk.coord.x == 3);
  CHECK(chunk.coord.z == -2);
  CHECK(directory.size() == 1u);
  CHECK_FALSE(directory.empty());

  // A second load of the same address returns the SAME chunk - it does
  // not replace the contents a caller may have written into it.
  chunk.value = 41;
  CountingChunk& again = directory.load(ws::world::ChunkCoord{3, -2});
  CHECK(&again == &chunk);
  CHECK(again.value == 41);
  CHECK(directory.size() == 1u);
  CHECK(CountingChunk::constructed == 1);
}

TEST_CASE("chunk directory: a failed lookup never creates") {
  CountingChunk::reset();
  Directory directory;

  CHECK(directory.find(ws::world::ChunkCoord{0, 0}) == nullptr);
  CHECK(directory.find(ws::world::ChunkCoord{-5, 7}) == nullptr);
  CHECK(directory.empty());
  CHECK(CountingChunk::constructed == 0);

  // The const overload answers the same nothing, and still creates none.
  const Directory& readonly = directory;
  CHECK(readonly.find(ws::world::ChunkCoord{0, 0}) == nullptr);
  CHECK(CountingChunk::constructed == 0);
  CHECK(readonly.empty());
}

TEST_CASE("chunk directory: unloading destroys the chunk") {
  CountingChunk::reset();
  Directory directory;
  CountingChunk& chunk = directory.load(ws::world::ChunkCoord{-1, 4});
  chunk.value = 7;
  CHECK(CountingChunk::destroyed == 0);

  CHECK(directory.unload(ws::world::ChunkCoord{-1, 4}));
  CHECK(CountingChunk::destroyed == 1);
  CHECK(directory.empty());
  CHECK(directory.find(ws::world::ChunkCoord{-1, 4}) == nullptr);

  // Dropping a chunk nobody loaded is a no-op, not an error.
  CHECK_FALSE(directory.unload(ws::world::ChunkCoord{-1, 4}));
  CHECK_FALSE(directory.unload(ws::world::ChunkCoord{99, 99}));
  CHECK(CountingChunk::destroyed == 1);
}

TEST_CASE("chunk directory: clear drops every loaded chunk exactly once") {
  CountingChunk::reset();
  Directory directory;
  (void)directory.load(ws::world::ChunkCoord{0, 0});
  (void)directory.load(ws::world::ChunkCoord{1, 0});
  (void)directory.load(ws::world::ChunkCoord{0, 1});
  (void)directory.load(ws::world::ChunkCoord{-3, -3});
  CHECK(directory.size() == 4u);

  directory.clear();
  CHECK(directory.empty());
  CHECK(CountingChunk::constructed == 4);
  CHECK(CountingChunk::destroyed == 4);
}

TEST_CASE("chunk directory: a held chunk reference survives further loads") {
  Directory directory;
  CountingChunk& first = directory.load(ws::world::ChunkCoord{0, 0});
  first.value = 11;

  // A generator writes through a chunk it grabbed while the directory
  // keeps filling; if nodes moved on growth that write would land
  // somewhere else entirely.
  for (int z = 0; z < 4; ++z) {
    for (int x = 0; x < 4; ++x) {
      (void)directory.load(ws::world::ChunkCoord{x, z});
    }
  }
  first.value = 12;
  CountingChunk* found = directory.find(ws::world::ChunkCoord{0, 0});
  REQUIRE(found != nullptr);
  CHECK(found == &first);
  CHECK(found->value == 12);
  CHECK(directory.size() == 16u);
}

TEST_CASE("chunk directory: for_each walks z-major, so the order is pinned") {
  Directory directory;
  for (int z = 1; z >= 0; --z) {
    for (int x = 2; x >= 0; --x) {
      (void)directory.load(ws::world::ChunkCoord{x, z});
    }
  }

  std::vector<ws::world::ChunkCoord> order;
  directory.for_each([&](CountingChunk& chunk) {
    order.push_back(chunk.coord);
    chunk.value += 1;
  });

  // Row by row, x ascending inside a row - the order the fixed
  // chunk-major volume walked, so a rebuilt caller sees no reordering.
  const std::vector<ws::world::ChunkCoord> expected{
      {0, 0}, {1, 0}, {2, 0}, {0, 1}, {1, 1}, {2, 1}};
  CHECK(order == expected);

  // The mutable overload really did reach the chunks.
  CountingChunk* chunk = directory.find(ws::world::ChunkCoord{2, 1});
  REQUIRE(chunk != nullptr);
  CHECK(chunk->value == 1);
}

TEST_CASE("chunk directory: the const for_each sees the same set") {
  Directory directory;
  (void)directory.load(ws::world::ChunkCoord{-2, -7});
  (void)directory.load(ws::world::ChunkCoord{5, 3});

  const Directory& readonly = directory;
  std::size_t visited = 0;
  readonly.for_each([&](const CountingChunk& chunk) {
    ++visited;
    CHECK_FALSE(chunk.label.empty());  // the payload's own default
  });
  CHECK(visited == directory.size());
  CHECK(visited == 2u);
}

TEST_CASE("chunk directory: bounds cover a sign-mixed loaded set") {
  Directory directory;
  (void)directory.load(ws::world::ChunkCoord{-4, -9});
  (void)directory.load(ws::world::ChunkCoord{6, 2});
  (void)directory.load(ws::world::ChunkCoord{0, -9});
  (void)directory.load(ws::world::ChunkCoord{-4, 2});

  const auto box = directory.bounds();
  CHECK_FALSE(box.empty());
  CHECK(box.min_x == -4);
  CHECK(box.max_x == 6);
  CHECK(box.min_z == -9);
  CHECK(box.max_z == 2);

  // Narrowing the loaded set narrows the box with it: unloading the
  // south-east chunk moves the max corner, and the box is recomputed
  // rather than remembered.
  CHECK(directory.unload(ws::world::ChunkCoord{6, 2}));
  const auto narrowed = directory.bounds();
  CHECK(narrowed.min_x == -4);
  CHECK(narrowed.max_x == 0);
  CHECK(narrowed.min_z == -9);
  CHECK(narrowed.max_z == 2);
}

TEST_CASE("chunk directory: an empty directory's bounds need no special case") {
  Directory directory;
  const auto box = directory.bounds();
  CHECK(box.empty());
  CHECK(box.min_x == 0);
  CHECK(box.min_z == 0);

  // The default answers a box a consumer can hand straight to an
  // extent computation without asking "is anything loaded?" first.
  (void)directory.load(ws::world::ChunkCoord{0, 0});
  CHECK_FALSE(directory.bounds().empty());
}

TEST_CASE("chunk directory: negative addresses are ordinary addresses") {
  Directory directory;
  // West of x = 0 and north of z = 0 is where a fixed volume broke; here
  // it is just another pair of coordinates.
  (void)directory.load(ws::world::ChunkCoord{-1, -1});
  CountingChunk* west = directory.find(ws::world::ChunkCoord{-1, -1});
  REQUIRE(west != nullptr);
  CHECK(west->coord.x == -1);
  CHECK(west->coord.z == -1);

  // And it is a DIFFERENT chunk from the origin, not an alias of it.
  CHECK(directory.find(ws::world::ChunkCoord{0, 0}) == nullptr);
  CHECK(directory.size() == 1u);
}