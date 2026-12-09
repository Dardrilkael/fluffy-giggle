// T2.8: sampler-based spawn, entry residency and collision boundaries.
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN

#include <atomic>
#include <memory>

#include <doctest/doctest.h>
#include <ws/jobs/errors.hpp>

#include "production_spawn.hpp"

namespace {

std::shared_ptr<const ws::rgba_terrain_core::WorldSampler> spawn_sampler() {
  static const auto sampler = [] {
    auto result = voxel::make_production_sampler(0xC0FFEEu);
    ws::rgba_terrain_core::WorldDataMapImages maps;
    (void)result->generate_rgba_region(
        voxel::terrain_world_profile::kPreviewOriginX,
        voxel::terrain_world_profile::kPreviewOriginZ, 1, 1,
        voxel::terrain_world_profile::settings(), nullptr, nullptr, &maps);
    return result;
  }();
  return sampler;
}

void check_spawn(const voxel::ProductionSpawn& spawn) {
  CHECK(spawn.x >= voxel::terrain_world_profile::kProductionOriginX);
  CHECK(spawn.z >= voxel::terrain_world_profile::kProductionOriginZ);
  CHECK(spawn.x < voxel::terrain_world_profile::kProductionOriginX +
                      voxel::terrain_world_profile::kProductionWidth);
  CHECK(spawn.z < voxel::terrain_world_profile::kProductionOriginZ +
                      voxel::terrain_world_profile::kProductionDepth);
  CHECK(spawn.ground_y >= 3);
  CHECK(spawn.ground_y + 1 < voxel::kWorldHeight);
}

}  // namespace

TEST_CASE("production spawn is deterministic and needs no resident World") {
  const voxel::ProductionTerrainGenerator generator{spawn_sampler()};
  voxel::World world;
  auto first = voxel::find_production_spawn(generator, -3, 5);
  REQUIRE(first.has_value());
  check_spawn(*first);
  CHECK(world.empty());
  auto second = voxel::find_production_spawn(generator, -3, 5);
  REQUIRE(second.has_value());
  CHECK(*first == *second);
  CHECK(world.empty());

  const auto address = ws::world::block_of(first->x, 0, first->z,
                                           voxel::kChunkSizeX,
                                           voxel::kChunkSizeZ).chunk;
  const auto initial = voxel::production_spawn_neighborhood(world, *first);
  CHECK(initial.required == 9u);
  CHECK(initial.resident == 0u);
  CHECK_FALSE(initial.ready());
  (void)world.load_chunk(address.x, address.z);
  CHECK(voxel::production_spawn_neighborhood(world, *first).resident == 1u);
  for (int dz = -1; dz <= 1; ++dz) {
    for (int dx = -1; dx <= 1; ++dx) {
      (void)world.load_chunk(address.x + dx, address.z + dz);
    }
  }
  CHECK(voxel::production_spawn_neighborhood(world, *first).ready());
}

TEST_CASE("production spawn searches inward from all finite plan corners") {
  const voxel::ProductionTerrainGenerator generator{spawn_sampler()};
  constexpr int min = static_cast<int>(
      voxel::terrain_world_profile::kProductionOriginX);
  constexpr int max = static_cast<int>(
      voxel::terrain_world_profile::kProductionOriginX +
      voxel::terrain_world_profile::kProductionWidth - 1);
  const int corners[4][2] = {{min, min}, {min, max}, {max, min}, {max, max}};
  for (const auto& corner : corners) {
    auto spawn = voxel::find_production_spawn(
        generator, corner[0], corner[1], 2);
    REQUIRE(spawn.has_value());
    check_spawn(*spawn);
    const voxel::World empty;
    const auto neighborhood = voxel::production_spawn_neighborhood(empty,
                                                                   *spawn);
    CHECK(neighborhood.required >= 4u);
    CHECK(neighborhood.required <= 9u);
  }
}

TEST_CASE("spawn neighborhood clips at plan edges without out-of-plan loads") {
  voxel::World world;
  const voxel::ProductionSpawn corner{-2048, 20, -2048};
  auto status = voxel::production_spawn_neighborhood(world, corner);
  CHECK(status.required == 4u);
  CHECK(status.resident == 0u);
  (void)world.load_chunk(-128, -128);
  (void)world.load_chunk(-127, -128);
  (void)world.load_chunk(-128, -127);
  (void)world.load_chunk(-127, -127);
  status = voxel::production_spawn_neighborhood(world, corner);
  CHECK(status.ready());

  const voxel::ProductionSpawn opposite{2047, 20, 2047};
  CHECK(voxel::production_spawn_neighborhood(world, opposite).required == 4u);
  for (int z = 126; z <= 127; ++z) {
    for (int x = 126; x <= 127; ++x) (void)world.load_chunk(x, z);
  }
  CHECK(voxel::production_spawn_neighborhood(world, opposite).ready());
}

TEST_CASE("production spawn honors cancellation before sampling") {
  const voxel::ProductionTerrainGenerator generator{spawn_sampler()};
  auto flag = std::make_shared<std::atomic<bool>>(true);
  const ws::jobs::CancelToken cancel{flag};
  auto result = voxel::find_production_spawn(generator, 0, 0, 0, cancel);
  REQUIRE_FALSE(result.has_value());
  CHECK(result.error().code ==
        static_cast<std::int32_t>(ws::jobs::JobError::cancelled));
  flag->store(false);
  CHECK(voxel::find_production_spawn(generator, 0, 0, 0, cancel).has_value());
}

TEST_CASE("unloaded and finite-boundary cells stop movement but not raycasts") {
  voxel::World world;
  (void)world.load_chunk(0, 0);
  const auto grid = world.collision_grid();
  CHECK(grid.valid());
  CHECK(grid.is_solid(-1, 20, 0));
  CHECK(grid.is_solid(16, 20, 0));
  CHECK(grid.is_solid(0, -1, 0));
  CHECK_FALSE(grid.is_solid(0, voxel::kWorldHeight, 0));
  CHECK(world.block_at(16, 20, 0) == voxel::Block::air);

  ws::physics3d::Aabb body{{14.5f, 20.0f, 0.25f},
                           {15.0f, 21.8f, 0.75f}};
  const auto moved = grid.sweep_aabb(body, {4.0f, 0.0f, 0.0f});
  CHECK(moved.hit_x);
  CHECK(moved.bounds.max.x <= 16.0f);
  const float origin[3] = {14.5f, 20.5f, 0.5f};
  const float direction[3] = {1.0f, 0.0f, 0.0f};
  CHECK_FALSE(world.raycast(origin, direction, 8.0f).hit);

  world.set_horizontal_bounds(voxel::World::HorizontalBounds{0, 0, 16, 16});
  CHECK(grid.is_solid(16, 20, 0));  // copied grid reads the same live policy
  CHECK(world.collision_grid().is_solid(-1, 20, 0));
}

TEST_CASE("a missing spawn neighborhood cannot be reported ready") {
  voxel::World world;
  const auto status = voxel::production_spawn_neighborhood(
      world, voxel::ProductionSpawn{0, -1, 0});
  CHECK(status.required == 0u);
  CHECK_FALSE(status.ready());
}
