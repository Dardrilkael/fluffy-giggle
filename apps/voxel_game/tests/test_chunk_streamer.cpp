// T2.3's owner-thread streaming contract. Generators are tiny deterministic
// chunks; gates make job ordering and cancellation observable without a GPU.

#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

#include <doctest/doctest.h>

#include <ws/jobs/errors.hpp>
#include <ws/world/chunk_lifecycle.hpp>
#include <ws/world/chunk_state.hpp>

#include "chunk_streamer.hpp"

namespace {

using voxel::Block;
using voxel::Chunk;
using voxel::ChunkStreamer;
using voxel::World;
using ws::world::ChunkCoord;
using ws::world::ChunkLifecycle;
using ws::world::DirtyFlag;

[[nodiscard]] ws::core::Result<Chunk> marked_chunk(
    ChunkCoord address, Block block = Block::stone) {
  Chunk chunk{address};
  chunk.blocks[static_cast<std::size_t>(voxel::block_index(0, 3, 0))] = block;
  chunk.state.lifecycle = ChunkLifecycle::kGenerating;
  return ws::core::Result<Chunk>{std::move(chunk)};
}

template <class Predicate>
[[nodiscard]] bool wait_until(Predicate predicate) {
  const auto deadline = std::chrono::steady_clock::now() +
                        std::chrono::seconds(5);
  while (std::chrono::steady_clock::now() < deadline) {
    if (predicate()) return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  return predicate();
}

template <class Predicate>
[[nodiscard]] bool pump_until(ChunkStreamer& streamer, World& world,
                              float focus_x, float focus_z,
                              Predicate predicate) {
  const auto deadline = std::chrono::steady_clock::now() +
                        std::chrono::seconds(5);
  while (std::chrono::steady_clock::now() < deadline) {
    streamer.update(world, focus_x, focus_z);
    if (predicate()) return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  streamer.update(world, focus_x, focus_z);
  return predicate();
}

}  // namespace

TEST_CASE("streamer: negative focus, nearest-first admission and bounded integration") {
  ws::jobs::JobSystem jobs{1};
  std::atomic<bool> release{false};
  std::mutex calls_mutex;
  std::vector<ChunkCoord> calls;
  ChunkStreamer::Config config;
  config.view_radius = 1;
  config.keep_radius = 1;
  config.max_requests_per_update = 2;
  config.max_completions_per_update = 1;
  config.max_unloads_per_update = 0;
  config.max_in_flight = 2;
  ChunkStreamer streamer{
      jobs,
      [&](ChunkCoord address, const ws::jobs::CancelToken& cancel)
          -> ws::core::Result<Chunk> {
        {
          const std::scoped_lock lock{calls_mutex};
          calls.push_back(address);
        }
        while (!release.load() && !cancel.cancelled()) {
          std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        if (cancel.cancelled()) {
          return ws::jobs::fail(ws::jobs::JobError::cancelled);
        }
        return marked_chunk(address);
      },
      config};
  World world;

  // Both coordinates floor to -1. Only two requests may be admitted, even
  // though the 3x3 view contains nine missing chunks.
  streamer.update(world, -0.2f, -0.2f);
  CHECK(streamer.stats().requests == 2);
  CHECK(streamer.stats().in_flight == 2);
  CHECK(world.empty());

  // Freeze admission so the completion budget is observable independently.
  config = streamer.config();
  config.max_requests_per_update = 0;
  streamer.set_config(config);
  release = true;
  REQUIRE(pump_until(streamer, world, -0.2f, -0.2f,
                     [&] { return streamer.stats().completions == 1; }));
  CHECK(world.chunk_count() == 1);
  CHECK(streamer.stats().in_flight == 1);
  REQUIRE(pump_until(streamer, world, -0.2f, -0.2f,
                     [&] { return streamer.stats().completions == 2; }));
  CHECK(world.chunk_count() == 2);
  CHECK(streamer.stats().in_flight == 0);

  const std::scoped_lock lock{calls_mutex};
  REQUIRE(calls.size() >= 2);
  CHECK(calls[0] == ChunkCoord{-1, -1});  // distance zero first
  CHECK(calls[1] == ChunkCoord{-2, -2});  // z-major, then x, at distance one
}

TEST_CASE("streamer: generation cancellation leaves an absent, retryable address") {
  ws::jobs::JobSystem jobs{1};
  std::atomic<bool> started{false};
  ChunkStreamer::Config config;
  config.view_radius = 0;
  config.keep_radius = 0;
  config.max_requests_per_update = 1;
  config.max_completions_per_update = 1;
  config.max_in_flight = 1;
  ChunkStreamer streamer{
      jobs,
      [&](ChunkCoord, const ws::jobs::CancelToken& cancel)
          -> ws::core::Result<Chunk> {
        started = true;
        while (!cancel.cancelled()) {
          std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return ws::jobs::fail(ws::jobs::JobError::cancelled);
      },
      config};
  World world;
  streamer.update(world, 0.0f, 0.0f);
  REQUIRE(wait_until([&] { return started.load(); }));

  config.max_requests_per_update = 0;
  streamer.set_config(config);
  REQUIRE(pump_until(streamer, world, 32.0f, 32.0f,
                     [&] { return streamer.stats().cancellations == 1; }));
  CHECK(streamer.stats().in_flight == 0);
  CHECK(world.empty());

  // Cancellation consumed the generating record rather than leaving a handle
  // that would suppress every future request for this address.
  config.max_requests_per_update = 1;
  streamer.set_config(config);
  streamer.update(world, 0.0f, 0.0f);
  CHECK(streamer.stats().requests == 2);
}

TEST_CASE("streamer: eviction is farthest-first and independently bounded") {
  ws::jobs::JobSystem jobs{1};
  ChunkStreamer::Config config;
  config.view_radius = 0;
  config.keep_radius = 0;
  config.max_requests_per_update = 0;
  config.max_unloads_per_update = 2;
  std::vector<ChunkCoord> unloaded;
  ChunkStreamer streamer{jobs, ChunkStreamer::Generator{}, config,
                         [&](int cx, int cz) {
                           unloaded.push_back(ChunkCoord{cx, cz});
                         }};
  World world;
  for (int cx = 1; cx <= 4; ++cx) (void)world.load_chunk(cx, 0);

  streamer.update(world, 0.0f, 0.0f);
  CHECK(streamer.stats().unloads == 2);
  CHECK(world.has_chunk(1, 0));
  CHECK(world.has_chunk(2, 0));
  CHECK_FALSE(world.has_chunk(3, 0));
  CHECK_FALSE(world.has_chunk(4, 0));
  REQUIRE(unloaded.size() == 2);
  CHECK(unloaded[0] == ChunkCoord{4, 0});
  CHECK(unloaded[1] == ChunkCoord{3, 0});

  streamer.update(world, 0.0f, 0.0f);
  CHECK(streamer.stats().unloads == 4);
  CHECK(world.empty());
}

TEST_CASE("streamer: unsaved cells are retained outside the keep band") {
  ws::jobs::JobSystem jobs{1};
  ChunkStreamer::Config config;
  config.view_radius = 0;
  config.keep_radius = 0;
  config.max_requests_per_update = 0;
  config.max_unloads_per_update = 2;
  ChunkStreamer streamer{jobs, ChunkStreamer::Generator{}, config};
  World world;
  (void)world.load_chunk(2, 0);
  REQUIRE(world.set_block(32, 4, 0, Block::bricks));

  streamer.update(world, 0.0f, 0.0f);
  CHECK(world.has_chunk(2, 0));
  CHECK(world.block_at(32, 4, 0) == Block::bricks);
  CHECK(streamer.stats().unloads == 0);
  CHECK(streamer.stats().unsaved_outside == 1);

  Chunk* chunk = world.find_chunk(2, 0);
  REQUIRE(chunk != nullptr);
  chunk->state.clear_dirty(DirtyFlag::kSave);
  streamer.update(world, 0.0f, 0.0f);
  CHECK_FALSE(world.has_chunk(2, 0));
  CHECK(streamer.stats().unloads == 1);
}

TEST_CASE("streamer: a late Result never overwrites another loader's cells") {
  ws::jobs::JobSystem jobs{1};
  std::atomic<bool> started{false};
  std::atomic<bool> release{false};
  ChunkStreamer::Config config;
  config.view_radius = 0;
  config.keep_radius = 0;
  config.max_requests_per_update = 1;
  config.max_completions_per_update = 1;
  config.max_in_flight = 1;
  ChunkStreamer streamer{
      jobs,
      [&](ChunkCoord address, const ws::jobs::CancelToken& cancel)
          -> ws::core::Result<Chunk> {
        started = true;
        while (!release.load() && !cancel.cancelled()) {
          std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        if (cancel.cancelled()) {
          return ws::jobs::fail(ws::jobs::JobError::cancelled);
        }
        return marked_chunk(address, Block::stone);
      },
      config};
  World world;
  streamer.update(world, 0.0f, 0.0f);
  REQUIRE(wait_until([&] { return started.load(); }));

  (void)world.load_chunk(0, 0);
  REQUIRE(world.set_block(0, 3, 0, Block::bricks));
  release = true;
  REQUIRE(pump_until(streamer, world, 0.0f, 0.0f,
                     [&] { return streamer.stats().discards == 1; }));
  CHECK(streamer.stats().completions == 0);
  CHECK(world.block_at(0, 3, 0) == Block::bricks);
  const Chunk* chunk = world.find_chunk(0, 0);
  REQUIRE(chunk != nullptr);
  CHECK(chunk->state.is_dirty(DirtyFlag::kSave));
}

TEST_CASE("streamer: adoption owes a mesh, not a save") {
  ws::jobs::JobSystem jobs{1};
  ChunkStreamer::Config config;
  config.view_radius = 0;
  config.keep_radius = 0;
  config.max_requests_per_update = 1;
  config.max_completions_per_update = 1;
  config.max_in_flight = 1;
  ChunkStreamer streamer{jobs,
                         [](ChunkCoord address,
                            const ws::jobs::CancelToken&) {
                           return marked_chunk(address);
                         },
                         config};
  World world;
  REQUIRE(pump_until(streamer, world, 0.0f, 0.0f,
                     [&] { return streamer.stats().completions == 1; }));
  const Chunk* chunk = world.find_chunk(0, 0);
  REQUIRE(chunk != nullptr);
  CHECK(chunk->coord == ChunkCoord{0, 0});
  CHECK(chunk->blocks[static_cast<std::size_t>(voxel::block_index(0, 3, 0))] ==
        Block::stone);
  CHECK(chunk->state.lifecycle == ChunkLifecycle::kDirty);
  CHECK(chunk->state.is_dirty(DirtyFlag::kMesh));
  CHECK_FALSE(chunk->state.is_dirty(DirtyFlag::kSave));
}

TEST_CASE("streamer: failed generation is consumed and can be requested again") {
  ws::jobs::JobSystem jobs{1};
  ChunkStreamer::Config config;
  config.view_radius = 0;
  config.keep_radius = 0;
  config.max_requests_per_update = 1;
  config.max_completions_per_update = 1;
  config.max_in_flight = 1;
  ChunkStreamer streamer{
      jobs,
      [](ChunkCoord, const ws::jobs::CancelToken&)
          -> ws::core::Result<Chunk> {
        return ws::jobs::fail(ws::jobs::JobError::exception, "injected failure");
      },
      config};
  World world;
  streamer.update(world, 0.0f, 0.0f);
  config.max_requests_per_update = 0;
  streamer.set_config(config);
  REQUIRE(pump_until(streamer, world, 0.0f, 0.0f,
                     [&] { return streamer.stats().failures == 1; }));
  CHECK(streamer.stats().in_flight == 0);
  CHECK(world.empty());

  config.max_requests_per_update = 1;
  streamer.set_config(config);
  streamer.update(world, 0.0f, 0.0f);
  CHECK(streamer.stats().requests == 2);
}

TEST_CASE("independent generation matches legacy terrain across tree seams") {
  constexpr std::uint32_t seed = 0xC0FFEEu;
  World legacy;
  legacy.generate(seed);
  std::vector<ChunkCoord> seam_chunks;
  legacy.for_each_chunk([&](int cx, int cz) {
    if (seam_chunks.size() >= 4) return;
    const Chunk* chunk = legacy.find_chunk(cx, cz);
    REQUIRE(chunk != nullptr);
    for (int y = 1; y < voxel::kChunkSizeY; ++y) {
      for (int z = 0; z < voxel::kChunkSizeZ; ++z) {
        for (int x = 0; x < voxel::kChunkSizeX; ++x) {
          const bool edge = x == 0 || x == voxel::kChunkSizeX - 1 ||
                            z == 0 || z == voxel::kChunkSizeZ - 1;
          if (edge && chunk->blocks[static_cast<std::size_t>(
                          voxel::block_index(x, y, z))] == Block::leaves) {
            seam_chunks.push_back(ChunkCoord{cx, cz});
            return;
          }
        }
      }
    }
  });
  REQUIRE_FALSE(seam_chunks.empty());

  for (const ChunkCoord address : seam_chunks) {
    auto generated = World::generate_chunk(address, seed);
    REQUIRE(generated.has_value());
    const Chunk* expected = legacy.find_chunk(address.x, address.z);
    REQUIRE(expected != nullptr);
    CHECK(generated->blocks == expected->blocks);
    for (std::size_t i = 0; i < generated->columns.size(); ++i) {
      CHECK(generated->columns[i].biome == expected->columns[i].biome);
      CHECK(generated->columns[i].feature_flags ==
            expected->columns[i].feature_flags);
    }
  }

  // Negative addresses have no legacy fixed-region counterpart; repeating the
  // pure function pins determinism on that side of the coordinate boundary.
  auto negative_a = World::generate_chunk(ChunkCoord{-3, 2}, seed);
  auto negative_b = World::generate_chunk(ChunkCoord{-3, 2}, seed);
  REQUIRE(negative_a.has_value());
  REQUIRE(negative_b.has_value());
  CHECK(negative_a->blocks == negative_b->blocks);
}

TEST_CASE("independent generation honours an already-cancelled token") {
  auto flag = std::make_shared<std::atomic<bool>>(true);
  const ws::jobs::CancelToken cancel{flag};
  auto result = World::generate_chunk(ChunkCoord{0, 0}, 0xC0FFEEu, cancel);
  REQUIRE_FALSE(result.has_value());
  CHECK(result.error().code ==
        static_cast<std::int32_t>(ws::jobs::JobError::cancelled));
}
