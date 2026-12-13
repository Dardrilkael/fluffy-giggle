#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "persistence/world_browser.hpp"
#include "persistence/world_paths.hpp"

#include <cstdint>
#include <map>
#include <semaphore>
#include <string>
#include <string_view>

#include "localization.hpp"

namespace {

using voxel::persistence::WorldBrowser;
using voxel::persistence::WorldCatalog;
using voxel::persistence::WorldIdentity;
using voxel::persistence::WorldId;

constexpr WorldIdentity kIdentity{42, 2, 1};

class FakeFileSystem final : public ws::settings::FileSystem {
 public:
  std::map<std::string, std::string, std::less<>> files;
  std::string fail_write_contains;
  int write_failures = 0;
  std::binary_semaphore* read_entered = nullptr;
  std::binary_semaphore* read_release = nullptr;

  [[nodiscard]] ws::core::Result<std::string> read(
      std::string_view path) const override {
    if (read_entered != nullptr) read_entered->release();
    if (read_release != nullptr) read_release->acquire();
    const auto found = files.find(path);
    if (found == files.end()) return ws::core::fail(1, "fake.fs", "missing");
    return found->second;
  }

  ws::core::Status write(std::string_view path,
                         std::string_view bytes) override {
    if (write_failures > 0 && path.find(fail_write_contains) != std::string_view::npos) {
      --write_failures;
      return ws::core::fail(1, "fake.fs", "injected write failure");
    }
    files[std::string{path} + ".tmp"] = std::string{bytes};
    files[std::string{path}] = std::string{bytes};
    files.erase(std::string{path} + ".tmp");
    return {};
  }

  ws::core::Status rename(std::string_view from,
                          std::string_view to) override {
    const auto found = files.find(from);
    if (found == files.end()) return ws::core::fail(1, "fake.fs", "missing");
    files[std::string{to}] = found->second;
    files.erase(found);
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

struct Harness {
  FakeFileSystem files;
  ws::platform::FakeMessageBoxes dialogs;
  std::int64_t now = 1000;
  WorldId next_id = 100;
  int directory_calls = 0;
  WorldBrowser browser;

  Harness()
      : browser{files, "saves", dialogs,
                {[this](std::string_view path) -> ws::core::Status {
                   ++directory_calls;
                   return path == "saves" ? ws::core::Status{}
                                          : ws::core::fail(1, "fake.fs", "bad root");
                 },
                 [this] { return now++; },
                 [this] { return next_id++; }}} {}
};

TEST_CASE("world browser: reload creates an empty snapshot before selection") {
  Harness harness;
  REQUIRE(harness.browser.reload());
  CHECK(harness.browser.busy());
  CHECK_FALSE(harness.browser.select(1));
  harness.browser.wait_idle();
  CHECK(harness.browser.last_succeeded());
  CHECK(harness.browser.worlds().empty());
  CHECK(harness.browser.selected() == nullptr);
  CHECK(harness.browser.revision() == 1);
  CHECK(harness.dialogs.calls.empty());
}

TEST_CASE("world browser: create and legacy import return owned selected entries") {
  Harness harness;
  REQUIRE(harness.browser.create("  Watershed  ", kIdentity));
  harness.browser.wait_idle();
  REQUIRE(harness.browser.selected() != nullptr);
  const auto created = *harness.browser.selected();
  CHECK(created.id == 100);
  CHECK(created.name == "Watershed");
  CHECK(created.path == voxel::persistence::world_directory(100));
  CHECK(harness.directory_calls == 1);

  harness.files.files[voxel::persistence::world_session_path(kIdentity.seed)] =
      "legacy bytes";
  REQUIRE(harness.browser.import_legacy("Old watershed", kIdentity));
  harness.browser.wait_idle();
  REQUIRE(harness.browser.selected() != nullptr);
  CHECK(harness.browser.selected()->id == 101);
  CHECK(harness.browser.selected()->path == "seed-42");
  CHECK(harness.files.files.at("saves/seed-42/session.json") == "legacy bytes");
  CHECK(harness.browser.find(created.id) != nullptr);
  CHECK_FALSE(harness.browser.select(999));
}

TEST_CASE("world browser: rename keeps identity and directory while ordering follows play") {
  Harness harness;
  REQUIRE(harness.browser.create("First", kIdentity));
  harness.browser.wait_idle();
  REQUIRE(harness.browser.create("Second", kIdentity));
  harness.browser.wait_idle();
  const std::string original_path = harness.browser.find(100)->path;
  REQUIRE(harness.browser.rename(100, "Renamed"));
  harness.browser.wait_idle();
  CHECK(harness.browser.find(100)->name == "Renamed");
  CHECK(harness.browser.find(100)->path == original_path);
  CHECK(harness.browser.worlds().front().id == 101);

  REQUIRE(harness.browser.select(100));
  REQUIRE(harness.browser.mark_played(100));
  harness.browser.wait_idle();
  REQUIRE(harness.browser.selected() != nullptr);
  CHECK(harness.browser.worlds().front().id == 100);
  CHECK(harness.browser.worlds().front().last_played_unix_seconds == 1002);
  CHECK(harness.browser.selected_id() == 100);
}

TEST_CASE("world browser: delete cancellation preserves state and confirmation removes files") {
  Harness harness;
  REQUIRE(harness.browser.create("Disposable", kIdentity));
  harness.browser.wait_idle();
  const auto entry = *harness.browser.selected();
  const std::string root = "saves/" + entry.path + "/";
  harness.files.files[root + "session.json"] = "session";
  harness.files.files[root + "unrecorded.txt"] = "keep";
  harness.dialogs.queue = {ws::platform::MessageBoxChoice::no};
  REQUIRE(harness.browser.request_delete(entry.id));
  harness.browser.wait_idle();
  CHECK(harness.browser.last_succeeded());
  CHECK(harness.browser.find(entry.id) != nullptr);
  CHECK(harness.files.files.contains(root + "session.json"));
  REQUIRE(harness.dialogs.calls.size() == 1);
  CHECK(harness.dialogs.calls[0].buttons == ws::platform::MessageBoxButtons::yes_no);

  harness.dialogs.queue = {ws::platform::MessageBoxChoice::yes};
  REQUIRE(harness.browser.request_delete(entry.id));
  harness.browser.wait_idle();
  CHECK(harness.browser.last_succeeded());
  CHECK(harness.browser.worlds().empty());
  CHECK_FALSE(harness.files.files.contains(root + "session.json"));
  CHECK(harness.files.files.at(root + "unrecorded.txt") == "keep");
  CHECK(harness.dialogs.calls.size() == 2);
}

TEST_CASE("world browser: unavailable confirmation preserves the selected world") {
  Harness harness;
  ws::platform::UnavailableMessageBoxes unavailable;
  WorldBrowser browser{harness.files, "saves", unavailable,
                       {[](std::string_view) -> ws::core::Status { return {}; },
                        [] { return std::int64_t{1000}; },
                        [] { return WorldId{100}; }}};
  REQUIRE(browser.create("Keep me", kIdentity));
  browser.wait_idle();
  REQUIRE(browser.selected() != nullptr);
  const auto before = *browser.selected();
  const std::string root = "saves/" + before.path + "/";
  harness.files.files[root + "session.json"] = "session";
  REQUIRE(browser.request_delete(before.id));
  browser.wait_idle();
  CHECK_FALSE(browser.last_succeeded());
  REQUIRE(browser.selected() != nullptr);
  CHECK(browser.selected()->id == before.id);
  CHECK(harness.files.files.at(root + "session.json") == "session");
}

TEST_CASE("world browser: failures preserve the visible catalog and durable bytes") {
  Harness harness;
  REQUIRE(harness.browser.create("Visible", kIdentity));
  harness.browser.wait_idle();
  const auto before = *harness.browser.selected();
  const std::string durable = harness.files.files.at("saves/worlds.json");
  const std::uint64_t revision = harness.browser.revision();

  REQUIRE(harness.browser.create("Visible", kIdentity));
  harness.browser.wait_idle();
  CHECK_FALSE(harness.browser.last_succeeded());
  CHECK(harness.browser.revision() == revision + 1);
  CHECK(harness.browser.selected_id() == before.id);
  CHECK(harness.browser.worlds().size() == 1);
  CHECK(harness.files.files.at("saves/worlds.json") == durable);

  harness.files.fail_write_contains = "worlds.json";
  harness.files.write_failures = 1;
  REQUIRE(harness.browser.rename(before.id, "Not durable"));
  harness.browser.wait_idle();
  CHECK_FALSE(harness.browser.last_succeeded());
  CHECK(harness.browser.find(before.id)->name == before.name);
  CHECK(harness.files.files.at("saves/worlds.json") == durable);

  harness.files.files["saves/worlds.json"] = "not json";
  REQUIRE(harness.browser.reload());
  harness.browser.wait_idle();
  CHECK_FALSE(harness.browser.last_succeeded());
  CHECK(harness.browser.find(before.id)->name == before.name);
  CHECK(harness.files.files.at("saves/worlds.json") == "not json");
}

TEST_CASE("world browser: a submitted operation keeps its submission locale") {
  struct LocaleGuard {
    ~LocaleGuard() { voxel::text::use_language(voxel::Language::english); }
  } locale_guard;
  voxel::text::use_language(voxel::Language::portuguese_brazil);

  Harness harness;
  // Force the catalog through read(), rather than its missing-file fast path.
  harness.files.files["saves/worlds.json"] = R"({"version":1,"worlds":[]})";
  std::binary_semaphore read_entered{0};
  std::binary_semaphore read_release{0};
  struct ReleaseGuard {
    std::binary_semaphore& gate;
    bool armed = true;
    ~ReleaseGuard() { release(); }
    void release() {
      if (!armed) return;
      armed = false;
      gate.release();
    }
  } release_guard{read_release};
  harness.files.read_entered = &read_entered;
  harness.files.read_release = &read_release;

  REQUIRE(harness.browser.reload());
  // Change the owner thread's language while the catalog read is definitely
  // blocked. The worker must finish with the locale captured by submit().
  voxel::text::use_language(voxel::Language::english);
  read_entered.acquire();
  release_guard.release();
  harness.browser.wait_idle();

  REQUIRE(harness.browser.last_succeeded());
  CHECK(harness.browser.status() ==
        voxel::text::get(voxel::strings::Locale::pt_BR,
                         voxel::strings::Id::browser_loaded));
  CHECK(harness.browser.status() != voxel::text::get(
            voxel::strings::Id::browser_loaded));

  // Failure presentation follows the same captured locale. The suffix remains
  // the original technical detail for diagnostics; the sentence is localized.
  harness.files.files["saves/worlds.json"] = "not json";
  release_guard.armed = true;
  voxel::text::use_language(voxel::Language::portuguese_brazil);
  REQUIRE(harness.browser.reload());
  voxel::text::use_language(voxel::Language::english);
  read_entered.acquire();
  release_guard.release();
  harness.browser.wait_idle();

  REQUIRE_FALSE(harness.browser.last_succeeded());
  const std::string portuguese_prefix = voxel::text::format(
      voxel::strings::Locale::pt_BR, voxel::strings::Id::browser_failed_format,
      "");
  const std::string english_prefix = voxel::text::format(
      voxel::strings::Id::browser_failed_format, "");
  CHECK(harness.browser.status().starts_with(portuguese_prefix));
  CHECK_FALSE(harness.browser.status().starts_with(english_prefix));
}

}  // namespace
