// T2.4: typed production regions are independent, pure chunk Results.

#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <string_view>
#include <thread>

#include <doctest/doctest.h>

#include <ws/jobs/errors.hpp>

#include "chunk_streamer.hpp"
#include "production_terrain.hpp"
#include "terrain_mapping.hpp"

namespace {

using voxel::Block;
using voxel::Chunk;
using voxel::ChunkStreamer;
using voxel::ProductionTerrainGenerator;
using voxel::World;
using ws::rgba_terrain_core::VoxelVolume;
using ws::rgba_terrain_core::WorldSampler;
using ws::world::ChunkCoord;

std::shared_ptr<const WorldSampler> production_sampler() {
  // The whole-plan hydrology cost is paid once for the complete test binary.
  static const auto sampler = voxel::make_production_sampler(0xC0FFEEu);
  return sampler;
}

template <class Predicate>
bool pump_until(ChunkStreamer& streamer, World& world, float x, float z,
                Predicate predicate) {
  const auto deadline = std::chrono::steady_clock::now() +
                        std::chrono::seconds(120);
  while (std::chrono::steady_clock::now() < deadline) {
    streamer.update(world, x, z);
    if (predicate()) return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  streamer.update(world, x, z);
  return predicate();
}

void check_against_volume(const Chunk& chunk, const VoxelVolume& volume,
                          int local_origin_x, int local_origin_z) {
  REQUIRE(volume.width >= static_cast<std::size_t>(local_origin_x +
                                                   voxel::kChunkSizeX));
  REQUIRE(volume.depth >= static_cast<std::size_t>(local_origin_z +
                                                   voxel::kChunkSizeZ));
  for (int z = 0; z < voxel::kChunkSizeZ; ++z) {
    for (int x = 0; x < voxel::kChunkSizeX; ++x) {
      const auto& first = volume.at(static_cast<std::size_t>(x + local_origin_x),
                                    0,
                                    static_cast<std::size_t>(z + local_origin_z));
      voxel::Biome biome = voxel::Biome::plains;
      REQUIRE(voxel::terrain_mapping::map_biome(first.biome_id, biome));
      const auto& column = chunk.columns[static_cast<std::size_t>(
          x + z * voxel::kChunkSizeX)];
      CHECK(column.biome == biome);
      CHECK(column.feature_flags == first.feature_flags);
      for (int y = 0; y < voxel::kWorldHeight; ++y) {
        const auto& source = volume.at(
            static_cast<std::size_t>(x + local_origin_x),
            static_cast<std::size_t>(y),
            static_cast<std::size_t>(z + local_origin_z));
        Block expected = Block::air;
        REQUIRE(voxel::terrain_mapping::map_voxel(source, expected));
        CHECK(chunk.blocks[static_cast<std::size_t>(
                  voxel::column_block_index(x, y, z))] == expected);
      }
    }
  }
}

}  // namespace

TEST_CASE("production chunks equal one canonical region, including shared edges") {
  const auto sampler = production_sampler();
  const ProductionTerrainGenerator generator{sampler};
  const auto settings = voxel::terrain_world_profile::settings();
  ws::rgba_terrain_core::WorldDataMapImages maps;
  const auto prewarm_start = std::chrono::steady_clock::now();
  (void)sampler->generate_rgba_region(
      voxel::terrain_world_profile::plan_x(-16),
      voxel::terrain_world_profile::plan_z(-16), 32, 32, settings,
      nullptr, nullptr, &maps);
  const auto canonical = ws::rgba_terrain_core::generate_voxel_volume(
      maps, settings);
  const auto prewarm_ms = std::chrono::duration<double, std::milli>(
      std::chrono::steady_clock::now() - prewarm_start).count();
  MESSAGE("production 32x32 cold region + hydrology pre-warm: ", prewarm_ms, " ms");
  const auto chunks_start = std::chrono::steady_clock::now();

  for (const ChunkCoord address : std::array<ChunkCoord, 4>{{
           ChunkCoord{-1, -1}, ChunkCoord{0, -1},
           ChunkCoord{-1, 0}, ChunkCoord{0, 0}}}) {
    auto generated = generator.generate(address);
    REQUIRE(generated.has_value());
    CHECK(generated->coord == address);
    CHECK(generated->state.lifecycle == ws::world::ChunkLifecycle::kGenerating);
    CHECK(generated->state.dirty == ws::world::DirtyFlag::kNone);
    check_against_volume(*generated, canonical,
                         address.x == 0 ? 16 : 0,
                         address.z == 0 ? 16 : 0);
  }
  const auto chunks_ms = std::chrono::duration<double, std::milli>(
      std::chrono::steady_clock::now() - chunks_start).count();
  MESSAGE("four warm chunks + byte comparisons: ", chunks_ms,
          " ms; average ", chunks_ms / 4.0, " ms");
}

TEST_CASE("production generation rejects cancellation and the finite boundary") {
  const ProductionTerrainGenerator generator{production_sampler()};
  CHECK(voxel::production_plan_contains(ChunkCoord{-128, -128}));
  CHECK(voxel::production_plan_contains(ChunkCoord{127, 127}));
  CHECK_FALSE(voxel::production_plan_contains(ChunkCoord{-129, 0}));
  CHECK_FALSE(voxel::production_plan_contains(ChunkCoord{128, 0}));
  CHECK_FALSE(voxel::production_plan_contains(ChunkCoord{0, -129}));
  CHECK_FALSE(voxel::production_plan_contains(ChunkCoord{0, 128}));

  auto outside = generator.generate(ChunkCoord{128, 0});
  REQUIRE_FALSE(outside.has_value());
  CHECK(std::string_view{outside.error().category} == "voxel.production_terrain");
  CHECK(outside.error().code == 1);

  auto flag = std::make_shared<std::atomic<bool>>(true);
  const ws::jobs::CancelToken cancel{flag};
  auto cancelled = generator.generate(ChunkCoord{0, 0}, cancel);
  REQUIRE_FALSE(cancelled.has_value());
  CHECK(cancelled.error().code ==
        static_cast<std::int32_t>(ws::jobs::JobError::cancelled));
}

TEST_CASE("production generation does not read or materialize a World") {
  World world;
  (void)world.load_chunk(0, 0);
  REQUIRE(world.set_block(0, 4, 0, Block::bricks));
  const ProductionTerrainGenerator generator{production_sampler()};
  auto generated = generator.generate(ChunkCoord{0, 0});
  REQUIRE(generated.has_value());
  CHECK(world.chunk_count() == 1);
  CHECK(world.block_at(0, 4, 0) == Block::bricks);
}

TEST_CASE("production streaming crosses the old 256-square in either completion order") {
  ws::jobs::JobSystem jobs{2};
  const ProductionTerrainGenerator generator{production_sampler()};
  ChunkStreamer::Config config;
  config.view_radius = 0;
  config.keep_radius = 0;
  config.max_requests_per_update = 1;
  config.max_completions_per_update = 1;
  config.max_in_flight = 1;
  ChunkStreamer streamer{
      jobs,
      [generator](ChunkCoord address, const ws::jobs::CancelToken& cancel) {
        return generator.generate(address, cancel);
      },
      config};
  streamer.reset_generator(
      [generator](ChunkCoord address, const ws::jobs::CancelToken& cancel) {
        return generator.generate(address, cancel);
      },
      voxel::production_plan_contains);
  World world;

  // X=256 and Z=-256 are both outside the retired 0..255 PNG footprint.
  const bool crossed = pump_until(streamer, world, 256.0f, 16.0f,
                                  [&] { return world.has_chunk(16, 1); });
  const auto stats = streamer.stats();
  INFO("requests=", stats.requests, " completions=", stats.completions,
       " failures=", stats.failures, " cancellations=", stats.cancellations,
       " discards=", stats.discards, " unloads=", stats.unloads,
       " in_flight=", stats.in_flight);
  REQUIRE(crossed);
  REQUIRE(pump_until(streamer, world, -256.0f, -16.0f,
                     [&] { return world.has_chunk(-16, -1); }));
  CHECK(world.block_at(256, 0, 16) != Block::count_);
  CHECK(streamer.stats().completions == 2);
}

TEST_CASE("terminal results outside current admission are discarded once") {
  ws::jobs::JobSystem jobs{1};
  std::atomic<bool> admitted{true};
  ChunkStreamer::Config config;
  config.view_radius = 0;
  config.keep_radius = 0;
  config.max_requests_per_update = 1;
  config.max_completions_per_update = 1;
  config.max_in_flight = 1;
  const ChunkStreamer::Generator generator =
      [](ChunkCoord, const ws::jobs::CancelToken&) -> ws::core::Result<Chunk> {
    return ws::core::fail(1, "test.outside", "outside current plan");
  };
  ChunkStreamer streamer{jobs, generator, config};
  streamer.reset_generator(generator, [&admitted](ChunkCoord) {
    return admitted.load();
  });
  World world;
  streamer.update(world, 0.0f, 0.0f);
  REQUIRE(streamer.stats().requests == 1);
  admitted = false;
  REQUIRE(pump_until(streamer, world, 0.0f, 0.0f,
                     [&] { return streamer.stats().discards == 1; }));
  for (int i = 0; i < 8; ++i) streamer.update(world, 0.0f, 0.0f);
  CHECK(world.chunk_count() == 0);
  CHECK(streamer.stats().requests == 1);
  CHECK(streamer.stats().discards == 1);
  CHECK(streamer.stats().failures == 0);
}

TEST_CASE("streamer finite admission never submits out-of-plan jobs") {
  ws::jobs::JobSystem jobs{1};
  ChunkStreamer::Config config;
  config.view_radius = 1;
  config.keep_radius = 1;
  config.max_requests_per_update = 16;
  config.max_in_flight = 16;
  const ProductionTerrainGenerator generator{production_sampler()};
  ChunkStreamer streamer{jobs, ChunkStreamer::Generator{}, config};
  streamer.reset_generator(
      [generator](ChunkCoord address, const ws::jobs::CancelToken& cancel) {
        return generator.generate(address, cancel);
      },
      voxel::production_plan_contains);
  CHECK(voxel::production_plan_contains(ChunkCoord{127, 127}));
  CHECK_FALSE(voxel::production_plan_contains(ChunkCoord{128, 127}));
  CHECK_FALSE(voxel::production_plan_contains(ChunkCoord{127, 128}));
  CHECK_FALSE(voxel::production_plan_contains(ChunkCoord{128, 128}));
  World world;
  streamer.update(world, 2047.0f, 2047.0f);

  // Of the nine addresses around the southeast corner, four fit completely.
  CHECK(streamer.stats().requests == 4);
  REQUIRE(pump_until(streamer, world, 2047.0f, 2047.0f,
                     [&] { return world.has_chunk(127, 127); }));
  CHECK(streamer.stats().requests == 4);
  CHECK(streamer.stats().failures == 0);
}
