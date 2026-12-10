#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "chunk_streamer.hpp"
#include "persistence/saved_chunk_source.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <thread>

namespace {

using voxel::Block;
using voxel::Chunk;
using voxel::ChunkOrigin;
using voxel::World;
using voxel::persistence::ChunkSourceError;
using voxel::persistence::RegionStore;
using voxel::persistence::SavedChunkSource;
using voxel::persistence::WorldIdentity;
using ws::world::ChunkCoord;
using ws::world::ChunkLifecycle;
using ws::world::DirtyFlag;

constexpr WorldIdentity kIdentity{42, 2, 1};

class FakeFileSystem final : public ws::settings::FileSystem {
 public:
  std::map<std::string, std::string, std::less<>> files;
  std::function<void()> on_write;
  bool fail_read = false;
  bool fail_write = false;
  int write_calls = 0;

  [[nodiscard]] ws::core::Result<std::string> read(
      std::string_view path) const override {
    if (fail_read) return ws::core::fail(1, "fake.fs", "injected read failure");
    const auto it = files.find(path);
    if (it == files.end()) return ws::core::fail(1, "fake.fs", "missing file");
    return it->second;
  }

  ws::core::Status write(std::string_view path,
                         std::string_view bytes) override {
    ++write_calls;
    if (fail_write) return ws::core::fail(1, "fake.fs", "injected write failure");
    if (on_write) on_write();
    const std::string temporary = std::string{path} + ".tmp";
    files[temporary] = std::string{bytes};
    return rename(temporary, path);
  }

  ws::core::Status rename(std::string_view from,
                          std::string_view to) override {
    const auto it = files.find(from);
    if (it == files.end()) return ws::core::fail(1, "fake.fs", "missing temp");
    std::string bytes = std::move(it->second);
    files.erase(it);
    files.insert_or_assign(std::string{to}, std::move(bytes));
    return {};
  }

  bool remove(std::string_view path) override {
    files.erase(std::string{path});
    return true;
  }

  [[nodiscard]] bool exists(std::string_view path) const override {
    return files.contains(path);
  }
};

[[nodiscard]] Chunk generated_chunk(ChunkCoord coord, Block block = Block::stone) {
  Chunk chunk{coord};
  chunk.generator_version = kIdentity.generator_version;
  chunk.content_version = kIdentity.content_version;
  std::fill(chunk.blocks.begin(), chunk.blocks.end(), block);
  chunk.state.lifecycle = ChunkLifecycle::kGenerating;
  return chunk;
}

void edit(World& world, int x, Block block) {
  REQUIRE(world.set_block(x, 4, 0, block));
}

TEST_CASE("saved source: only edits write and every edit advances save revision") {
  FakeFileSystem files;
  SavedChunkSource source{files, "world/regions", kIdentity};
  World world;
  Chunk& chunk = world.load_chunk(0, 0);
  chunk.generator_version = kIdentity.generator_version;
  chunk.content_version = kIdentity.content_version;
  chunk.state.lifecycle = ChunkLifecycle::kGenerating;
  REQUIRE(ws::world::transition(chunk.state.lifecycle, ChunkLifecycle::kResident));

  CHECK(source.save_chunk(chunk));
  CHECK(files.write_calls == 0);  // pristine/generated terrain is regenerable
  edit(world, 0, Block::stone);
  CHECK(chunk.edit_revision == 1);
  CHECK(chunk.saved_revision == 0);
  CHECK(source.save_chunk(chunk));
  CHECK(files.write_calls == 1);
  CHECK(chunk.edit_revision == 1);
  CHECK(chunk.saved_revision == 1);
  CHECK_FALSE(chunk.state.is_dirty(DirtyFlag::kSave));

  CHECK(source.save_chunk(chunk));
  CHECK(files.write_calls == 1);
  edit(world, 0, Block::bricks);
  const auto coalesced_revision = chunk.state.revision;
  edit(world, 0, Block::glass);
  CHECK(chunk.edit_revision == 3);
  CHECK(chunk.state.revision == coalesced_revision);
  CHECK(source.save_chunk(chunk));
  CHECK(chunk.saved_revision == 3);
  CHECK_FALSE(chunk.state.is_dirty(DirtyFlag::kSave));

  const auto reloaded = source.load_saved(ChunkCoord{0, 0});
  REQUIRE(reloaded.has_value());
  CHECK(reloaded->blocks[static_cast<std::size_t>(voxel::block_index(0, 4, 0))] ==
        Block::glass);
  CHECK_FALSE(reloaded->state.is_dirty(DirtyFlag::kSave));
}

TEST_CASE("saved source: a newer edit during durable write stays save-dirty") {
  FakeFileSystem files;
  SavedChunkSource source{files, "world/regions", kIdentity};
  World world;
  Chunk& chunk = world.load_chunk(0, 0);
  chunk.generator_version = kIdentity.generator_version;
  chunk.content_version = kIdentity.content_version;
  chunk.state.lifecycle = ChunkLifecycle::kGenerating;
  REQUIRE(ws::world::transition(chunk.state.lifecycle, ChunkLifecycle::kResident));
  edit(world, 0, Block::stone);
  REQUIRE(source.save_chunk(chunk));

  edit(world, 0, Block::bricks);  // snapshot revision 2
  files.on_write = [&] { edit(world, 0, Block::glass); };  // revision 3
  REQUIRE(source.save_chunk(chunk));
  files.on_write = {};
  CHECK(chunk.edit_revision == 3);
  CHECK(chunk.saved_revision == 2);
  CHECK(chunk.state.is_dirty(DirtyFlag::kSave));
  CHECK(world.block_at(0, 4, 0) == Block::glass);

  const auto durable = source.load_saved(ChunkCoord{0, 0});
  REQUIRE(durable.has_value());
  CHECK(durable->blocks[static_cast<std::size_t>(voxel::block_index(0, 4, 0))] ==
        Block::bricks);
  REQUIRE(source.save_chunk(chunk));
  CHECK(chunk.saved_revision == 3);
  CHECK_FALSE(chunk.state.is_dirty(DirtyFlag::kSave));
}

TEST_CASE("saved source: hit wins, only a genuine miss generates") {
  FakeFileSystem files;
  SavedChunkSource source{files, "world/regions", kIdentity};
  World world;
  Chunk& chunk = world.load_chunk(-1, 2);
  chunk.generator_version = kIdentity.generator_version;
  chunk.content_version = kIdentity.content_version;
  chunk.state.lifecycle = ChunkLifecycle::kGenerating;
  REQUIRE(ws::world::transition(chunk.state.lifecycle, ChunkLifecycle::kResident));
  REQUIRE(world.set_block(-16, 4, 32, Block::bricks));
  REQUIRE(source.save_chunk(chunk));

  int generated = 0;
  const voxel::ChunkGenerator generator = [&](ChunkCoord coord,
                                               const ws::jobs::CancelToken&) {
    ++generated;
    return ws::core::Result<Chunk>{generated_chunk(coord)};
  };
  auto hit = source.load_or_generate(ChunkCoord{-1, 2}, {}, generator);
  REQUIRE(hit.has_value());
  CHECK(hit->origin == ChunkOrigin::saved);
  CHECK(generated == 0);
  CHECK(hit->chunk.blocks[static_cast<std::size_t>(voxel::block_index(0, 4, 0))] ==
        Block::bricks);
  CHECK_FALSE(hit->chunk.state.is_dirty(DirtyFlag::kSave));

  auto miss = source.load_or_generate(ChunkCoord{3, 4}, {}, generator);
  REQUIRE(miss.has_value());
  CHECK(miss->origin == ChunkOrigin::generated);
  CHECK(generated == 1);
  CHECK(source.save_chunk(miss->chunk));
  CHECK(files.write_calls == 1);  // generation alone never consumes disk
}

TEST_CASE("saved source: incompatible and corrupt saves never regenerate or overwrite") {
  FakeFileSystem files;
  RegionStore regions{files, "world/regions"};
  Chunk old = generated_chunk(ChunkCoord{0, 0}, Block::bricks);
  old.generator_version = 1;
  REQUIRE(regions.save_chunk(old));
  const std::string path = "world/regions/r.0.0.vxr";
  const std::string original = files.files.at(path);
  SavedChunkSource source{files, "world/regions", kIdentity};
  int generated = 0;
  const voxel::ChunkGenerator generator = [&](ChunkCoord coord,
                                               const ws::jobs::CancelToken&) {
    ++generated;
    return ws::core::Result<Chunk>{generated_chunk(coord)};
  };

  auto incompatible = source.load_or_generate(ChunkCoord{0, 0}, {}, generator);
  REQUIRE_FALSE(incompatible.has_value());
  CHECK(incompatible.error().code ==
        static_cast<std::int32_t>(ChunkSourceError::incompatible_generator));
  CHECK(std::string_view{incompatible.error().category} == "voxel.source");
  CHECK(generated == 0);
  CHECK(files.files.at(path) == original);

  Chunk incompatible_content = generated_chunk(ChunkCoord{0, 0});
  incompatible_content.content_version = 99;
  SavedChunkSource other_content{files, "other/regions", kIdentity};
  const auto rejected = other_content.save_chunk(incompatible_content);
  REQUIRE_FALSE(rejected.has_value());
  CHECK(rejected.error().code ==
        static_cast<std::int32_t>(ChunkSourceError::incompatible_content));
  CHECK_FALSE(files.files.contains("other/regions/r.0.0.vxr"));

  files.files[path].assign(64, 'x');
  const std::string corrupt = files.files.at(path);
  auto damaged = source.load_or_generate(ChunkCoord{0, 0}, {}, generator);
  REQUIRE_FALSE(damaged.has_value());
  CHECK(std::string_view{damaged.error().category} == "voxel.region");
  CHECK(generated == 0);
  CHECK(files.files.at(path) == corrupt);

  files.fail_read = true;
  auto io = source.load_or_generate(ChunkCoord{0, 0}, {}, generator);
  REQUIRE_FALSE(io.has_value());
  CHECK(std::string_view{io.error().category} == "voxel.region");
  CHECK(generated == 0);
  CHECK(files.files.at(path) == corrupt);
}

TEST_CASE("saved source: failed writes preserve the unsaved revision") {
  FakeFileSystem files;
  SavedChunkSource source{files, "world/regions", kIdentity};
  World world;
  Chunk& chunk = world.load_chunk(0, 0);
  chunk.generator_version = kIdentity.generator_version;
  chunk.content_version = kIdentity.content_version;
  chunk.state.lifecycle = ChunkLifecycle::kResident;
  REQUIRE(world.set_block(0, 4, 0, Block::bricks));
  files.fail_write = true;
  const auto failed = source.save_chunk(chunk);
  REQUIRE_FALSE(failed.has_value());
  CHECK(chunk.edit_revision == 1);
  CHECK(chunk.saved_revision == 0);
  CHECK(chunk.state.is_dirty(DirtyFlag::kSave));
  CHECK_FALSE(files.files.contains("world/regions/r.0.0.vxr"));

  files.fail_write = false;
  REQUIRE(source.save_chunk(chunk));
  CHECK(chunk.saved_revision == 1);
  CHECK_FALSE(chunk.state.is_dirty(DirtyFlag::kSave));
  CHECK(voxel::persistence::world_region_root(42) ==
        "saves/seed-42/regions");
}

TEST_CASE("streamer: saved and generated origins integrate save-clean") {
  ws::jobs::JobSystem jobs{1};
  voxel::ChunkStreamer::Config config;
  config.view_radius = 0;
  config.keep_radius = 0;
  config.max_requests_per_update = 1;
  config.max_completions_per_update = 1;
  config.max_in_flight = 1;
  voxel::ChunkStreamer streamer{jobs, {}, config};
  streamer.reset_source([](ChunkCoord coord, const ws::jobs::CancelToken&)
                            -> ws::core::Result<voxel::ChunkLoad> {
    return voxel::ChunkLoad{generated_chunk(coord, Block::bricks),
                            ChunkOrigin::saved};
  });
  World world;
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (streamer.stats().completions == 0 &&
         std::chrono::steady_clock::now() < deadline) {
    streamer.update(world, 0.0f, 0.0f);
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  streamer.update(world, 0.0f, 0.0f);
  CHECK(streamer.stats().completions == 1);
  CHECK(streamer.stats().saved_loads == 1);
  CHECK(streamer.stats().generated_chunks == 0);
  const Chunk* loaded = world.find_chunk(0, 0);
  REQUIRE(loaded != nullptr);
  CHECK(loaded->state.is_dirty(DirtyFlag::kMesh));
  CHECK_FALSE(loaded->state.is_dirty(DirtyFlag::kSave));

  World generated_world;
  streamer.reset_source([](ChunkCoord coord, const ws::jobs::CancelToken&)
                            -> ws::core::Result<voxel::ChunkLoad> {
    return voxel::ChunkLoad{generated_chunk(coord), ChunkOrigin::generated};
  });
  const auto generated_deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (streamer.stats().generated_chunks == 0 &&
         std::chrono::steady_clock::now() < generated_deadline) {
    streamer.update(generated_world, 0.0f, 0.0f);
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  streamer.update(generated_world, 0.0f, 0.0f);
  CHECK(streamer.stats().completions == 2);
  CHECK(streamer.stats().saved_loads == 1);
  CHECK(streamer.stats().generated_chunks == 1);
  const Chunk* generated = generated_world.find_chunk(0, 0);
  REQUIRE(generated != nullptr);
  CHECK_FALSE(generated->state.is_dirty(DirtyFlag::kSave));
}

}  // namespace
