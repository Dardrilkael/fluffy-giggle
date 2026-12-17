#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN

#include "island_world.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cstdint>
#include <vector>

namespace {

TEST_CASE("island layout is seed-stable and independent of request order") {
  const voxel::IslandLayout first{0xC0FFEEu};
  const voxel::IslandLayout second{0xC0FFEEu};
  const auto origin = first.cell(0, 0);
  REQUIRE(origin.has_value());
  CHECK(*origin == *second.cell(0, 0));

  std::vector<voxel::IslandDescriptor> forward;
  std::vector<voxel::IslandDescriptor> reverse;
  for (std::int64_t z = -8; z <= 8; ++z) {
    for (std::int64_t x = -8; x <= 8; ++x) {
      const auto a = first.cell(x, z);
      const auto b = second.cell(x, z);
      REQUIRE(a.has_value() == b.has_value());
      if (a) {
        CHECK(*a == *b);
        forward.push_back(*a);
      }
    }
  }
  for (std::int64_t z = 8; z >= -8; --z) {
    for (std::int64_t x = 8; x >= -8; --x) {
      if (const auto island = first.cell(x, z)) reverse.push_back(*island);
    }
  }
  std::sort(forward.begin(), forward.end(),
            [](const auto& a, const auto& b) {
    if (a.cell_z != b.cell_z) return a.cell_z < b.cell_z;
    return a.cell_x < b.cell_x;
  });
  std::sort(reverse.begin(), reverse.end(),
            [](const auto& a, const auto& b) {
    if (a.cell_z != b.cell_z) return a.cell_z < b.cell_z;
    return a.cell_x < b.cell_x;
  });
  REQUIRE(forward.size() == reverse.size());
  CHECK(forward == reverse);
}

TEST_CASE("jittered neighboring islands cannot overlap and retain an ocean gap") {
  const voxel::IslandLayout layout{0x123456789ABCDEF0ull};
  std::vector<voxel::IslandDescriptor> islands;
  for (std::int64_t z = -12; z <= 12; ++z) {
    for (std::int64_t x = -12; x <= 12; ++x) {
      if (auto island = layout.cell(x, z)) islands.push_back(*island);
    }
  }

  REQUIRE(islands.size() > 100);
  for (const auto& a : islands) {
    for (const auto& b : islands) {
      if (a.cell_z == b.cell_z && b.cell_x == a.cell_x + 1) {
        const auto gap = b.origin_x -
            (a.origin_x + voxel::IslandLayout::kIslandSize);
        CHECK(gap >= voxel::IslandLayout::kMinimumOceanGap);
      }
      if (a.cell_x == b.cell_x && b.cell_z == a.cell_z + 1) {
        const auto gap = b.origin_z -
            (a.origin_z + voxel::IslandLayout::kIslandSize);
        CHECK(gap >= voxel::IslandLayout::kMinimumOceanGap);
      }
    }
  }
  CHECK(voxel::IslandLayout::kMinimumOceanGap == 2048);
}

TEST_CASE("island intersection handles negative coordinates without allocation") {
  const voxel::IslandLayout layout{77};
  std::optional<voxel::IslandDescriptor> negative;
  for (std::int64_t z = -16; z < 0 && !negative; ++z) {
    for (std::int64_t x = -16; x < 0; ++x) {
      negative = layout.cell(x, z);
      if (negative) break;
    }
  }
  REQUIRE(negative.has_value());
  CHECK(negative->cell_x < 0);
  CHECK(negative->cell_z < 0);
  const auto found = layout.intersecting(
      negative->origin_x + 100, negative->origin_z + 100,
      negative->origin_x + 200, negative->origin_z + 200);
  REQUIRE_FALSE(found.overflow);
  REQUIRE(found.size() == 1);
  CHECK(found.front() == *negative);

  CHECK(voxel::IslandLayout::floor_div(-1, 16) == -1);
  CHECK(voxel::IslandLayout::floor_div(-16, 16) == -1);
  CHECK(voxel::IslandLayout::floor_div(-17, 16) == -2);
}

TEST_CASE("an empty island cell is open sea when neighboring cells are empty") {
  const voxel::IslandLayout layout{0xFACEu};
  bool found_empty = false;
  std::int64_t empty_x = 0;
  std::int64_t empty_z = 0;
  for (std::int64_t z = 2; z < 20 && !found_empty; ++z) {
    for (std::int64_t x = 2; x < 20; ++x) {
      if (!layout.cell(x, z)) {
        empty_x = x;
        empty_z = z;
        found_empty = true;
        break;
      }
    }
  }
  REQUIRE(found_empty);
  const auto center_x = empty_x * voxel::IslandLayout::kCellPitch;
  const auto center_z = empty_z * voxel::IslandLayout::kCellPitch;
  const auto found = layout.intersecting(
      center_x - 16, center_z - 16, center_x + 16, center_z + 16);
  CHECK_FALSE(found.overflow);
  CHECK(found.empty());
}

TEST_CASE("oversized intersection queries fail closed") {
  const voxel::IslandLayout layout{42};
  const auto found = layout.intersecting(0, 0, 1'000'000, 1'000'000);
  CHECK(found.overflow);
  CHECK(found.empty());
}

}  // namespace
