#include <doctest/doctest.h>

#include <cstdint>
#include <type_traits>

#include <ws/gameplay/chunked_grid3d.hpp>
#include <ws/world/chunked_grid3d.hpp>

// The one-release alias for the T2.1 move. Guards two things at once:
// the old spelling still names the moved template, and the gameplay lib
// really does link ws::world (this TU cannot compile otherwise).
namespace {
using Alias = ws::gameplay::ChunkedGrid3D<std::uint8_t, 2, 3, 4, 5, 6>;
using Moved = ws::world::ChunkedGrid3D<std::uint8_t, 2, 3, 4, 5, 6>;
}  // namespace

static_assert(std::is_same_v<Alias, Moved>,
              "ws::gameplay::ChunkedGrid3D must be the ws::world template, "
              "not a fork of it");

TEST_CASE("chunked grid alias: the alias behaves as the moved type") {
  Alias grid;
  CHECK_FALSE(grid.initialized());
  grid.reset(7);
  CHECK(grid.initialized());
  CHECK(grid.chunk(1, 2).size() == Alias::kCellsPerChunk);
  CHECK(*grid.try_at(4, 4, 5) == 7);

  // Writing through the old spelling lands in the new one's memory: the
  // alias is the same type, not a copy of the implementation.
  *grid.try_at(3, 4, 5) = 11;
  CHECK(*grid.try_at(3, 4, 5) == 11);
  CHECK(grid.try_at(-1, 0, 0) == nullptr);
}