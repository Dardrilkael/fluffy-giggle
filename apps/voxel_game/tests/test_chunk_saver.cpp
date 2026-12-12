#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "persistence/chunk_saver.hpp"
#include "persistence/world_manifest.hpp"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

using voxel::Block;
using voxel::Chunk;
using voxel::World;
using voxel::persistence::ChunkSaveService;
using voxel::persistence::SavedChunkSource;
using voxel::persistence::WorldIdentity;
using voxel::persistence::world_region_root;
using voxel::persistence::world_root;
using voxel::persistence::world_session_path;
using ws::world::ChunkLifecycle;
using ws::world::DirtyFlag;

constexpr WorldIdentity kIdentity{42, 2, 1};
const std::string kRegionPath = "saves/seed-42/regions/r.0.0.vxr";
const std::string kSessionPath = "saves/seed-42/session.json";

class FakeFileSystem final : public ws::settings::FileSystem {
 public:
  std::map<std::string, std::string, std::less<>> files;
  std::vector<std::string> events;
  std::function<void(std::string_view)> on_write;
  std::string fail_write_contains;
  std::string fail_remove_contains;
  int write_failures = 0;
  int remove_failures = 0;

  [[nodiscard]] ws::core::Result<std::string> read(
      std::string_view path) const override {
    const auto it = files.find(path);
    if (it == files.end()) return ws::core::fail(1, "fake.fs", "missing file");
    return it->second;
  }

  ws::core::Status write(std::string_view path,
                         std::string_view bytes) override {
    events.push_back("write:" + std::string{path});
    if (on_write) on_write(path);
    if (write_failures > 0 &&
        std::string_view{path}.find(fail_write_contains) !=
            std::string_view::npos) {
      --write_failures;
      return ws::core::fail(1, "fake.fs", "injected write failure");
    }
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
    events.push_back("remove:" + std::string{path});
    if (remove_failures > 0 &&
        std::string_view{path}.find(fail_remove_contains) !=
            std::string_view::npos) {
      --remove_failures;
      return false;
    }
    files.erase(std::string{path});
    return true;
  }

  [[nodiscard]] bool exists(std::string_view path) const override {
    return files.contains(path);
  }
};

struct Harness {
  FakeFileSystem files;
  ChunkSaveService::Config config;
  std::string fail_directory;
  std::atomic<bool> writing{false};
  std::atomic<bool> release{false};

  void gate_first_region_write() {
    files.on_write = [this](std::string_view path) {
      if (path.find(".vxr") != std::string_view::npos &&
          !writing.exchange(true)) {
        while (!release.load()) std::this_thread::yield();
      }
    };
  }

  Harness() {
    config.autosave_seconds = 0.0f;
    config.max_queued_snapshots = 8;
    config.max_completions_per_update = 2;
    config.recovery_clock = [] { return std::int64_t{1234}; };
    config.ensure_directory = [this](std::string_view path) -> ws::core::Status {
      files.events.push_back("directory:" + std::string{path});
      if (path == fail_directory) {
        return ws::core::fail(1, "fake.fs", "injected directory failure");
      }
      return ws::core::Status{};
    };
  }
};

[[nodiscard]] World dirty_world(int count) {
  World world;
  for (int i = 0; i < count; ++i) {
    Chunk& chunk = world.load_chunk(i, 0);
    chunk.generator_version = kIdentity.generator_version;
    chunk.content_version = kIdentity.content_version;
    chunk.state.lifecycle = ChunkLifecycle::kResident;
    REQUIRE(world.set_block(i * voxel::kChunkSizeX, 4, 0, Block::bricks));
  }
  return world;
}

[[nodiscard]] std::size_t event_index(
    const std::vector<std::string>& events, std::string_view needle) {
  const auto it = std::find_if(events.begin(), events.end(), [&](const auto& e) {
    return e.find(needle) != std::string::npos;
  });
  REQUIRE(it != events.end());
  return static_cast<std::size_t>(std::distance(events.begin(), it));
}

[[nodiscard]] std::size_t event_count(
    const std::vector<std::string>& events, std::string_view needle) {
  return static_cast<std::size_t>(std::count_if(
      events.begin(), events.end(),
      [&](const auto& e) { return e.find(needle) != std::string::npos; }));
}

void wait_until(std::atomic<bool>& condition, std::atomic<bool>& release) {
  for (int i = 0; i < 100000 && !condition.load(); ++i) {
    std::this_thread::yield();
  }
  release.store(true);  // destruction cannot deadlock after a failed REQUIRE
  REQUIRE(condition.load());
}

[[nodiscard]] ws::platform::Autosave recovery(Harness& harness) {
  return ws::platform::Autosave{
      harness.files, kSessionPath, world_root(kIdentity.seed) + "/recovery",
      harness.config.recovery_clock, harness.config.ensure_directory};
}

[[nodiscard]] ws::core::Result<ChunkSaveService::SessionLoad> wait_for_load(
    ChunkSaveService& saver) {
  std::optional<ws::core::Result<ChunkSaveService::SessionLoad>> loaded;
  for (int i = 0; i < 100000 && !loaded; ++i) {
    loaded = saver.take_session_load();
    if (!loaded) std::this_thread::yield();
  }
  REQUIRE(loaded.has_value());
  return std::move(*loaded);
}

[[nodiscard]] voxel::persistence::SessionSnapshot complete_snapshot() {
  auto snapshot = voxel::persistence::default_session_snapshot(kIdentity);
  snapshot.world_name = "Persistent watershed";
  snapshot.created_unix_seconds = 1765440000;
  snapshot.game_time_seconds = 912.5;
  snapshot.player = ws::physics3d::CharacterPose{
      {4.5f, 72.25f, -8.75f}, {1.25f, -0.5f, 2.0f}, 7.25f, -1.125f};
  snapshot.inventory[0] = {voxel::Item::iron_pickaxe, 1, 23};
  snapshot.inventory[1] = {voxel::Item::glass, 7, 0};
  snapshot.inventory[26] = {voxel::Item::coal, 64, 0};
  snapshot.hotbar_slot = 7;
  snapshot.settings = {0.0075f, 93.0f, 384.0f};
  return snapshot;
}

[[nodiscard]] voxel::persistence::WorldEntry managed_world(
    Harness& harness, voxel::persistence::WorldId id = 123) {
  voxel::persistence::WorldCatalog catalog{harness.files, "saves"};
  REQUIRE(catalog.load());
  auto entry = catalog.create("Managed watershed", kIdentity, 1765440000, id);
  REQUIRE(entry.has_value());
  harness.config.world_root = "saves/" + entry->path;
  harness.config.manifest_path = "saves/worlds.json";
  harness.config.world_id = id;
  return *entry;
}

TEST_CASE("chunk saver: one disk worker commits in recovery order") {
  Harness harness;
  ChunkSaveService saver{harness.files, kIdentity, harness.config};
  World world = dirty_world(2);
  CHECK(saver.disk_thread_count() == 1);

  saver.request_flush();
  saver.update(world, 0.0f);
  REQUIRE(saver.flush(world));

  for (int i = 0; i < 2; ++i) {
    const Chunk* chunk = world.find_chunk(i, 0);
    REQUIRE(chunk != nullptr);
    CHECK(chunk->saved_revision == 1);
    CHECK_FALSE(chunk->state.is_dirty(DirtyFlag::kSave));
    CHECK(chunk->state.lifecycle == ChunkLifecycle::kDirty);
  }
  CHECK(harness.files.files.contains(kRegionPath));
  CHECK(harness.files.files.contains(kSessionPath));
  const auto probe = recovery(harness).probe();
  REQUIRE(probe.has_value());
  CHECK_FALSE(probe->has_value());

  SavedChunkSource source{harness.files, world_region_root(kIdentity.seed),
                          kIdentity};
  const auto loaded = source.load_saved({1, 0});
  REQUIRE(loaded.has_value());
  CHECK(loaded->blocks[static_cast<std::size_t>(voxel::block_index(0, 4, 0))] ==
        Block::bricks);

  const auto& events = harness.files.events;
  CHECK(event_index(events, "directory:saves/seed-42") <
        event_index(events, ".autosave"));
  CHECK(event_index(events, "directory:saves/seed-42/regions") <
        event_index(events, ".autosave"));
  CHECK(event_index(events, "write:") < event_index(events, ".marker"));
  CHECK(event_index(events, ".autosave") < event_index(events, ".vxr"));
  CHECK(event_index(events, ".vxr") <
        event_index(events, "write:saves/seed-42/session.json"));
  CHECK(event_index(events, "write:saves/seed-42/session.json") <
        event_index(events, "remove:"));
  REQUIRE(events.size() >= 2);
  CHECK(events[events.size() - 2].find(".marker") != std::string::npos);
  CHECK(events.back().find(".autosave") != std::string::npos);
  CHECK(saver.stats().session_commits == 1);
  CHECK(saver.stats().recovery_finishes == 1);
}

TEST_CASE("chunk saver: owner edits never race the immutable disk snapshot") {
  Harness harness;
  harness.config.max_queued_snapshots = 1;
  ChunkSaveService saver{harness.files, kIdentity, harness.config};
  World world = dirty_world(1);
  Chunk& chunk = *world.find_chunk(0, 0);
  harness.gate_first_region_write();

  saver.request_flush();
  saver.update(world, 0.0f);
  wait_until(harness.writing, harness.release);
  REQUIRE(world.set_block(0, 4, 0, Block::glass));  // owner revision 2
  harness.release.store(true);
  saver.join(world);

  CHECK(chunk.edit_revision == 2);
  CHECK(chunk.saved_revision == 1);
  CHECK(chunk.state.is_dirty(DirtyFlag::kSave));
  CHECK(chunk.state.lifecycle == ChunkLifecycle::kDirty);
  SavedChunkSource source{harness.files, world_region_root(kIdentity.seed),
                          kIdentity};
  auto durable = source.load_saved({0, 0});
  REQUIRE(durable.has_value());
  CHECK(durable->blocks[static_cast<std::size_t>(voxel::block_index(0, 4, 0))] ==
        Block::bricks);

  REQUIRE(saver.flush(world));
  CHECK(chunk.saved_revision == 2);
  CHECK_FALSE(chunk.state.is_dirty(DirtyFlag::kSave));
  durable = source.load_saved({0, 0});
  REQUIRE(durable.has_value());
  CHECK(durable->blocks[static_cast<std::size_t>(voxel::block_index(0, 4, 0))] ==
        Block::glass);
}

TEST_CASE("chunk saver: stale success cannot acknowledge a newer baseline") {
  Harness harness;
  ChunkSaveService saver{harness.files, kIdentity, harness.config};
  World world = dirty_world(1);
  Chunk& chunk = *world.find_chunk(0, 0);
  harness.gate_first_region_write();

  saver.request_flush();
  saver.update(world, 0.0f);
  wait_until(harness.writing, harness.release);
  chunk.saved_revision = chunk.edit_revision;  // a newer completion won
  chunk.state.clear_dirty(DirtyFlag::kSave);
  harness.release.store(true);
  saver.join(world);

  CHECK(saver.stats().stale_completions == 1);
  CHECK(saver.stats().saved_chunks == 0);
  CHECK(chunk.saved_revision == 1);
  CHECK_FALSE(chunk.state.is_dirty(DirtyFlag::kSave));
}

TEST_CASE("chunk saver: snapshot admission and completion integration are independent") {
  Harness harness;
  harness.config.max_queued_snapshots = 2;
  harness.config.max_completions_per_update = 1;
  ChunkSaveService saver{harness.files, kIdentity, harness.config};
  World world = dirty_world(5);
  harness.gate_first_region_write();

  saver.request_flush();
  saver.update(world, 0.0f);
  CHECK(saver.stats().queued_snapshots == 2);
  CHECK(saver.stats().batches == 1);
  saver.update(world, 100.0f);
  CHECK(saver.stats().queued_snapshots == 2);
  CHECK(saver.stats().batches == 1);
  harness.release.store(true);

  for (int i = 0; i < 100000 && saver.stats().saved_chunks == 0; ++i) {
    saver.update(world, 0.0f);
    std::this_thread::yield();
  }
  REQUIRE(saver.stats().saved_chunks == 1);
  CHECK(saver.stats().completed_results == 1);
  saver.update(world, 0.0f);
  CHECK(saver.stats().saved_chunks == 2);
  REQUIRE(saver.flush(world));
  CHECK(saver.stats().saved_chunks == 5);
  for (int i = 0; i < 5; ++i) {
    CHECK_FALSE(world.find_chunk(i, 0)->state.is_dirty(DirtyFlag::kSave));
  }
}

TEST_CASE("chunk saver: failed region write retains the old save and retries explicitly") {
  Harness harness;
  ChunkSaveService saver{harness.files, kIdentity, harness.config};
  World world = dirty_world(1);
  REQUIRE(saver.flush(world));
  const std::string old_region = harness.files.files.at(kRegionPath);
  const std::string old_session = harness.files.files.at(kSessionPath);
  Chunk& chunk = *world.find_chunk(0, 0);
  REQUIRE(world.set_block(0, 4, 0, Block::glass));

  harness.files.fail_write_contains = ".vxr";
  harness.files.write_failures = 1;
  const auto failed = saver.flush(world);
  REQUIRE_FALSE(failed.has_value());
  CHECK(chunk.edit_revision == 2);
  CHECK(chunk.saved_revision == 1);
  CHECK(chunk.state.is_dirty(DirtyFlag::kSave));
  CHECK(harness.files.files.at(kRegionPath) == old_region);
  CHECK(harness.files.files.at(kSessionPath) == old_session);
  CHECK(saver.take_error().has_value());
  const auto probe = recovery(harness).probe();
  REQUIRE(probe.has_value());
  REQUIRE(probe->has_value());

  const std::size_t attempts = event_count(harness.files.events, ".vxr");
  saver.update(world, 100.0f);  // periodic saves disabled: no tight retry
  CHECK(event_count(harness.files.events, ".vxr") == attempts);
  REQUIRE(saver.flush(world));
  CHECK(chunk.saved_revision == 2);
  CHECK_FALSE(chunk.state.is_dirty(DirtyFlag::kSave));
  CHECK(harness.files.files.at(kRegionPath) != old_region);
  const auto finished = recovery(harness).probe();
  REQUIRE(finished.has_value());
  CHECK_FALSE(finished->has_value());
}

TEST_CASE("chunk saver: session failure retries without rewriting clean chunks") {
  Harness harness;
  ChunkSaveService saver{harness.files, kIdentity, harness.config};
  World world = dirty_world(1);
  REQUIRE(saver.flush(world));
  const std::string old_session = harness.files.files.at(kSessionPath);
  Chunk& chunk = *world.find_chunk(0, 0);
  REQUIRE(world.set_block(0, 4, 0, Block::glass));

  harness.files.fail_write_contains = kSessionPath;
  harness.files.write_failures = 1;
  REQUIRE_FALSE(saver.flush(world));
  CHECK(chunk.saved_revision == 2);
  CHECK_FALSE(chunk.state.is_dirty(DirtyFlag::kSave));
  CHECK(harness.files.files.at(kSessionPath) == old_session);
  const auto before = event_count(harness.files.events, ".vxr");
  REQUIRE(saver.flush(world));
  CHECK(event_count(harness.files.events, ".vxr") == before);
  CHECK(saver.stats().session_commits == 2);
  CHECK(saver.stats().recovery_finishes == 2);
}

TEST_CASE("chunk saver: every recovery commit failure preserves its ordering contract") {
  SUBCASE("directory preparation fails before any content write") {
    Harness harness;
    harness.fail_directory = world_region_root(kIdentity.seed);
    ChunkSaveService saver{harness.files, kIdentity, harness.config};
    World world = dirty_world(1);
    REQUIRE_FALSE(saver.flush(world));
    CHECK(event_count(harness.files.events, "write:") == 0);
    CHECK(world.find_chunk(0, 0)->state.is_dirty(DirtyFlag::kSave));
  }
  SUBCASE("recovery content failure prevents marker and region commits") {
    Harness harness;
    ChunkSaveService saver{harness.files, kIdentity, harness.config};
    World world = dirty_world(1);
    harness.files.fail_write_contains = ".autosave";
    harness.files.write_failures = 1;
    REQUIRE_FALSE(saver.flush(world));
    CHECK(event_count(harness.files.events, ".marker") == 0);
    CHECK(event_count(harness.files.events, ".vxr") == 0);
    CHECK(event_count(harness.files.events,
                      "write:saves/seed-42/session.json") == 0);
  }
  SUBCASE("marker failure prevents region and session commits") {
    Harness harness;
    ChunkSaveService saver{harness.files, kIdentity, harness.config};
    World world = dirty_world(1);
    harness.files.fail_write_contains = ".marker";
    harness.files.write_failures = 1;
    REQUIRE_FALSE(saver.flush(world));
    CHECK(event_count(harness.files.events, ".vxr") == 0);
    CHECK(event_count(harness.files.events,
                      "write:saves/seed-42/session.json") == 0);
    CHECK(event_count(harness.files.events, "remove:") == 0);
  }
  SUBCASE("marker removal failure leaves the recoverable pair") {
    Harness harness;
    ChunkSaveService saver{harness.files, kIdentity, harness.config};
    World world = dirty_world(1);
    harness.files.fail_remove_contains = ".marker";
    harness.files.remove_failures = 1;
    REQUIRE_FALSE(saver.flush(world));
    CHECK(world.find_chunk(0, 0)->saved_revision == 1);
    CHECK(event_count(harness.files.events, ".autosave") >= 1);
    const auto probe = recovery(harness).probe();
    REQUIRE(probe.has_value());
    CHECK(probe->has_value());
  }
  SUBCASE("content removal failure leaves only an unclaimed orphan") {
    Harness harness;
    ChunkSaveService saver{harness.files, kIdentity, harness.config};
    World world = dirty_world(1);
    harness.files.fail_remove_contains = ".autosave";
    harness.files.remove_failures = 1;
    REQUIRE_FALSE(saver.flush(world));
    const auto probe = recovery(harness).probe();
    REQUIRE(probe.has_value());
    CHECK_FALSE(probe->has_value());
  }
}

TEST_CASE("chunk saver: autosave interval, pause request and orderly exit") {
  Harness harness;
  harness.config.autosave_seconds = 5.0f;
  ChunkSaveService saver{harness.files, kIdentity, harness.config};
  World world = dirty_world(1);
  saver.update(world, 4.9f);
  CHECK(saver.stats().batches == 0);
  saver.update(world, 0.1f);
  CHECK(saver.stats().batches == 1);
  REQUIRE(saver.flush(world));

  Chunk& chunk = *world.find_chunk(0, 0);
  REQUIRE(world.set_block(0, 4, 0, Block::glass));
  saver.update(world, 1.0f);
  CHECK(saver.stats().batches == 1);
  saver.request_flush();  // Paused uses the same nonblocking drain.
  saver.update(world, 0.0f);
  CHECK(saver.stats().batches == 2);
  REQUIRE(saver.flush(world));
  CHECK(chunk.saved_revision == 2);
  CHECK(saver.stats().recovery_finishes == 2);

  const auto sessions = saver.stats().session_commits;
  REQUIRE(saver.flush(world));  // clean orderly exit still commits the session
  CHECK(saver.stats().session_commits == sessions + 1);
}

TEST_CASE("chunk saver: edit quit relaunch restores blocks and every session field") {
  Harness harness;
  const auto saved = complete_snapshot();
  {
    ChunkSaveService saver{harness.files, kIdentity, harness.config};
    World world = dirty_world(2);
    REQUIRE(saver.flush(world, saved));
  }

  ChunkSaveService saver{harness.files, kIdentity, harness.config};
  saver.request_session_load();
  auto loaded = wait_for_load(saver);
  REQUIRE(loaded.has_value());
  REQUIRE(loaded->found);
  const auto& session = loaded->snapshot;
  CHECK(session.identity.seed == saved.identity.seed);
  CHECK(session.identity.generator_version == saved.identity.generator_version);
  CHECK(session.identity.content_version == saved.identity.content_version);
  CHECK(session.world_name == saved.world_name);
  CHECK(session.created_unix_seconds == saved.created_unix_seconds);
  CHECK(session.game_time_seconds == saved.game_time_seconds);
  REQUIRE(session.player.has_value());
  CHECK(session.player->position.x == saved.player->position.x);
  CHECK(session.player->position.y == saved.player->position.y);
  CHECK(session.player->position.z == saved.player->position.z);
  CHECK(session.player->velocity.x == saved.player->velocity.x);
  CHECK(session.player->velocity.y == saved.player->velocity.y);
  CHECK(session.player->velocity.z == saved.player->velocity.z);
  CHECK(session.player->yaw_radians == saved.player->yaw_radians);
  CHECK(session.player->pitch_radians == saved.player->pitch_radians);
  CHECK(session.hotbar_slot == saved.hotbar_slot);
  CHECK(session.settings.mouse_sensitivity == saved.settings.mouse_sensitivity);
  CHECK(session.settings.fov_degrees == saved.settings.fov_degrees);
  CHECK(session.settings.render_distance == saved.settings.render_distance);
  for (std::size_t i = 0; i < voxel::kInventorySize; ++i) {
    CHECK(session.inventory[i].item == saved.inventory[i].item);
    CHECK(session.inventory[i].count == saved.inventory[i].count);
    CHECK(session.inventory[i].wear == saved.inventory[i].wear);
  }

  SavedChunkSource source{harness.files, world_region_root(kIdentity.seed),
                          kIdentity};
  for (int i = 0; i < 2; ++i) {
    const auto chunk = source.load_saved({i, 0});
    REQUIRE(chunk.has_value());
    CHECK(chunk->blocks[static_cast<std::size_t>(
              voxel::block_index(0, 4, 0))] == Block::bricks);
  }
}

TEST_CASE("chunk saver: clean chunks still autosave fresh player and time") {
  Harness harness;
  harness.config.autosave_seconds = 5.0f;
  ChunkSaveService saver{harness.files, kIdentity, harness.config};
  World world;
  auto snapshot = complete_snapshot();
  saver.update(world, 4.9f, snapshot);
  CHECK(saver.stats().batches == 0);
  snapshot.game_time_seconds = 1000.0;
  snapshot.player->position.x = 19.25f;
  saver.update(world, 0.1f, snapshot);
  REQUIRE(saver.flush(world, snapshot));
  CHECK(saver.stats().session_commits == 1);
  CHECK(event_count(harness.files.events, ".vxr") == 0);

  saver.request_session_load();
  const auto loaded = wait_for_load(saver);
  REQUIRE(loaded.has_value());
  REQUIRE(loaded->found);
  CHECK(loaded->snapshot.game_time_seconds == 1000.0);
  REQUIRE(loaded->snapshot.player.has_value());
  CHECK(loaded->snapshot.player->position.x == 19.25f);
}

TEST_CASE("chunk saver: final snapshot follows an older active batch") {
  Harness harness;
  ChunkSaveService saver{harness.files, kIdentity, harness.config};
  World world = dirty_world(1);
  auto first = complete_snapshot();
  first.game_time_seconds = 1.0;
  auto final = first;
  final.game_time_seconds = 2.0;
  final.player->pitch_radians = 0.75f;
  harness.gate_first_region_write();

  saver.request_flush();
  saver.update(world, 0.0f, first);
  wait_until(harness.writing, harness.release);
  saver.request_flush();
  saver.update(world, 0.0f, final);
  CHECK(saver.stats().batches == 1);
  harness.release.store(true);
  REQUIRE(saver.flush(world, final));
  CHECK(saver.stats().session_commits == 2);

  saver.request_session_load();
  const auto loaded = wait_for_load(saver);
  REQUIRE(loaded.has_value());
  REQUIRE(loaded->found);
  CHECK(loaded->snapshot.game_time_seconds == 2.0);
  REQUIRE(loaded->snapshot.player.has_value());
  CHECK(loaded->snapshot.player->pitch_radians == 0.75f);
}

TEST_CASE("chunk saver: missing load is distinct from a durable session") {
  Harness harness;
  ChunkSaveService saver{harness.files, kIdentity, harness.config};
  saver.request_session_load();
  const auto loaded = wait_for_load(saver);
  REQUIRE(loaded.has_value());
  CHECK_FALSE(loaded->found);
  CHECK(harness.files.events.empty());
}

TEST_CASE("chunk saver: rejected initial load cannot be overwritten") {
  Harness harness;
  const std::string future = R"({"version":999,"seed":42,"keep":"original"})";
  harness.files.files[kSessionPath] = future;
  ChunkSaveService saver{harness.files, kIdentity, harness.config};
  saver.request_session_load();
  const auto loaded = wait_for_load(saver);
  REQUIRE_FALSE(loaded.has_value());
  CHECK(harness.files.files.at(kSessionPath) == future);
  const auto events = harness.files.events;

  World world = dirty_world(1);
  const auto snapshot = complete_snapshot();
  saver.update(world, 100.0f, snapshot);
  REQUIRE_FALSE(saver.flush(world, snapshot));
  CHECK(harness.files.files.at(kSessionPath) == future);
  CHECK(harness.files.events == events);
  CHECK(world.find_chunk(0, 0)->state.is_dirty(DirtyFlag::kSave));
}

TEST_CASE("chunk saver: managed paths and inventory precede every data write") {
  Harness harness;
  const auto entry = managed_world(harness);
  const std::string root = harness.config.world_root;
  const std::string region = root + "/regions/r.0.0.vxr";
  const std::string session = root + "/session.json";
  World world = dirty_world(1);
  {
    ChunkSaveService saver{harness.files, kIdentity, harness.config};
    REQUIRE(saver.flush(world, complete_snapshot()));
    CHECK(harness.files.files.contains(region));
    CHECK(harness.files.files.contains(session));
    CHECK_FALSE(harness.files.files.contains(kRegionPath));
    CHECK_FALSE(harness.files.files.contains(kSessionPath));
    const auto& events = harness.files.events;
    CHECK(event_index(events, "write:saves/worlds.json") <
          event_index(events, ".autosave"));
    CHECK(event_index(events, "write:saves/worlds.json") <
          event_index(events, ".vxr"));
    CHECK(event_index(events, "write:saves/worlds.json") <
          event_index(events, "write:" + session));
  }

  voxel::persistence::WorldCatalog catalog{harness.files, "saves"};
  REQUIRE(catalog.load());
  const auto* indexed = catalog.find(entry.id);
  REQUIRE(indexed != nullptr);
  for (const std::string& path : {
           std::string{"session.json"}, std::string{"session.json.tmp"},
           std::string{"regions/r.0.0.vxr"},
           std::string{"regions/r.0.0.vxr.tmp"}}) {
    CHECK(std::find(indexed->files.begin(), indexed->files.end(), path) !=
          indexed->files.end());
  }
  CHECK(std::any_of(indexed->files.begin(), indexed->files.end(),
                    [](const std::string& path) {
                      return path.find(".autosave") != std::string::npos;
                    }));
  CHECK(std::any_of(indexed->files.begin(), indexed->files.end(),
                    [](const std::string& path) {
                      return path.find(".marker") != std::string::npos;
                    }));

  const std::string old_region = harness.files.files.at(region);
  const std::string old_session = harness.files.files.at(session);
  REQUIRE(world.set_block(0, 4, 0, Block::glass));
  Chunk& new_region = world.load_chunk(32, 0);
  new_region.generator_version = kIdentity.generator_version;
  new_region.content_version = kIdentity.content_version;
  new_region.state.lifecycle = ChunkLifecycle::kResident;
  REQUIRE(world.set_block(32 * voxel::kChunkSizeX, 4, 0, Block::glass));
  {
    ChunkSaveService saver{harness.files, kIdentity, harness.config};
    harness.files.fail_write_contains = "worlds.json";
    harness.files.write_failures = 1;
    REQUIRE_FALSE(saver.flush(world, complete_snapshot()));
    CHECK(harness.files.files.at(region) == old_region);
    CHECK(harness.files.files.at(session) == old_session);
    CHECK(world.find_chunk(0, 0)->state.is_dirty(DirtyFlag::kSave));
  }

  harness.files.files[root + "/unrecorded.txt"] = "preserve";
  harness.files.files["saves/unrelated.txt"] = "preserve";
  REQUIRE(catalog.remove(entry.id));
  CHECK_FALSE(harness.files.files.contains(region));
  CHECK_FALSE(harness.files.files.contains(session));
  CHECK(harness.files.files.at(root + "/unrecorded.txt") == "preserve");
  CHECK(harness.files.files.at("saves/unrelated.txt") == "preserve");
}

TEST_CASE("chunk saver: managed world migrates an identity-only v1 session") {
  Harness harness;
  const auto entry = managed_world(harness);
  const std::string session = harness.config.world_root + "/session.json";
  harness.files.files[session] =
      R"({"version":1,"seed":42,"generator_version":2,"content_version":1,"keep":"retained"})";
  ChunkSaveService saver{harness.files, kIdentity, harness.config};
  saver.request_session_load();
  auto loaded = wait_for_load(saver);
  REQUIRE(loaded.has_value());
  REQUIRE(loaded->found);
  CHECK(loaded->snapshot.world_name == "World");
  CHECK(loaded->snapshot.created_unix_seconds == 0);
  CHECK_FALSE(loaded->snapshot.player.has_value());
  CHECK(loaded->snapshot.retained.find("keep") != nullptr);

  loaded->snapshot.world_name = entry.name;
  loaded->snapshot.created_unix_seconds = entry.created_unix_seconds;
  World world;
  REQUIRE(saver.flush(world, loaded->snapshot));
  CHECK(harness.files.files.at(session).find("\"version\": 2") !=
        std::string::npos);
  CHECK(harness.files.files.at(session).find("\"keep\": \"retained\"") !=
        std::string::npos);
}

TEST_CASE("chunk saver: cancellation joins without clearing unsaved revisions") {
  Harness harness;
  ChunkSaveService saver{harness.files, kIdentity, harness.config};
  World world = dirty_world(1);
  Chunk& chunk = *world.find_chunk(0, 0);
  harness.gate_first_region_write();

  saver.request_flush();
  saver.update(world, 0.0f);
  wait_until(harness.writing, harness.release);
  saver.cancel();
  harness.release.store(true);
  saver.join(world);

  CHECK_FALSE(saver.stats().batch_active);
  CHECK(chunk.edit_revision == 1);
  CHECK(chunk.saved_revision == 0);
  CHECK(chunk.state.is_dirty(DirtyFlag::kSave));
  CHECK(chunk.state.lifecycle == ChunkLifecycle::kDirty);
  const auto probe = recovery(harness).probe();
  REQUIRE(probe.has_value());
  CHECK(probe->has_value());
}

}  // namespace
