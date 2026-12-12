#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "persistence/world_manifest.hpp"

#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace {

namespace json = ws::settings::json;
using voxel::persistence::WorldCatalog;
using voxel::persistence::WorldEntry;
using voxel::persistence::WorldIdentity;
using voxel::persistence::WorldManifest;

constexpr WorldIdentity kIdentity{42, 2, 1};

class FakeFileSystem final : public ws::settings::FileSystem {
 public:
  std::map<std::string, std::string, std::less<>> files;
  std::vector<std::string> removed;
  int write_failures = 0;
  int remove_failures = 0;

  [[nodiscard]] ws::core::Result<std::string> read(
      std::string_view path) const override {
    const auto found = files.find(path);
    if (found == files.end()) return ws::core::fail(1, "fake.fs", "missing");
    return found->second;
  }

  ws::core::Status write(std::string_view path,
                         std::string_view bytes) override {
    if (write_failures > 0) {
      --write_failures;
      return ws::core::fail(1, "fake.fs", "injected write failure");
    }
    files[std::string{path} + ".tmp"] = std::string{bytes};
    return rename(std::string{path} + ".tmp", path);
  }

  ws::core::Status rename(std::string_view from,
                          std::string_view to) override {
    const auto found = files.find(from);
    if (found == files.end()) return ws::core::fail(1, "fake.fs", "no temp");
    files[std::string{to}] = found->second;
    files.erase(found);
    return {};
  }

  bool remove(std::string_view path) override {
    removed.emplace_back(path);
    if (remove_failures > 0) {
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

TEST_CASE("world manifest: create, exact round trip and unknown fields") {
  FakeFileSystem files;
  WorldCatalog catalog{files, "saves"};
  auto created = catalog.create("  First world  ", kIdentity, 100, 7);
  REQUIRE(created);
  CHECK(created->name == "First world");
  CHECK(created->id == 7);
  CHECK(created->path == "worlds/0000000000000007");
  CHECK(created->files == std::vector<std::string>{"session.json"});
  CHECK(files.files.contains("saves/worlds.json"));

  auto parsed = json::parse(files.files.at("saves/worlds.json"));
  REQUIRE(parsed);
  parsed->as_object()->set("future_root", json::Value::text("keep"));
  json::Object& entry = *parsed->as_object()->find("worlds")->as_array()
                             ->front().as_object();
  entry.set("future_entry", json::Value::integer(99));
  files.files["saves/worlds.json"] = json::write(*parsed);

  WorldCatalog loaded{files, "saves"};
  REQUIRE(loaded.load());
  REQUIRE(loaded.find(7) != nullptr);
  CHECK(loaded.mark_played(7, 200));
  auto reparsed = json::parse(files.files.at("saves/worlds.json"));
  REQUIRE(reparsed);
  REQUIRE(reparsed->as_object()->find("future_root") != nullptr);
  CHECK(*reparsed->as_object()->find("future_root")->as_text() == "keep");
  CHECK(reparsed->as_object()->find("worlds")->as_array()
            ->front().as_object()->find("future_entry")->get_integer() == 99);
}

TEST_CASE("world manifest: names are unique, bounded and transactionally renamed") {
  FakeFileSystem files;
  WorldCatalog catalog{files, "saves"};
  REQUIRE(catalog.create("Alpha", kIdentity, 100, 1));
  REQUIRE(catalog.create("Beta", kIdentity, 101, 2));
  CHECK_FALSE(catalog.create(" alpha ", kIdentity, 102, 3));
  CHECK_FALSE(catalog.create("", kIdentity, 102, 3));
  CHECK_FALSE(catalog.create("bad\nname", kIdentity, 102, 3));
  CHECK_FALSE(catalog.create(std::string(65, 'x'), kIdentity, 102, 3));
  CHECK_FALSE(catalog.create("duplicate id", kIdentity, 102, 1));
  CHECK_FALSE(catalog.create("duplicate path", kIdentity, 102, 3,
                             "worlds/0000000000000001"));
  CHECK(catalog.worlds().size() == 2);
  CHECK_FALSE(catalog.rename(2, "ALPHA"));
  CHECK(catalog.rename(2, "  Renamed  "));
  CHECK(catalog.find(2)->path == "worlds/0000000000000002");
  CHECK(catalog.find(2)->name == "Renamed");

  const std::string before = files.files.at("saves/worlds.json");
  files.write_failures = 1;
  CHECK_FALSE(catalog.rename(2, "Not durable"));
  CHECK(catalog.find(2)->name == "Renamed");
  CHECK(files.files.at("saves/worlds.json") == before);
  files.write_failures = 1;
  CHECK_FALSE(catalog.create("Not durable", kIdentity, 102, 3));
  CHECK(catalog.find(3) == nullptr);
  CHECK(files.files.at("saves/worlds.json") == before);
}

TEST_CASE("world manifest: malformed and newer files preserve the loaded catalog") {
  FakeFileSystem files;
  WorldCatalog catalog{files, "saves"};
  REQUIRE(catalog.create("Safe", kIdentity, 100, 1));
  const std::string durable = files.files.at("saves/worlds.json");
  for (const std::string& bad : {
           "{", "[]", R"({"version":2,"worlds":[]})",
           R"({"version":1,"worlds":[{"id":1,"name":"Unsafe","path":"../outside","seed":42,"created_unix_seconds":0,"last_played_unix_seconds":0,"generator_version":2,"content_version":1,"files":["session.json"]}]})",
           R"({"version":1,"worlds":[{"id":1,"name":"Unsafe","path":"worlds/one","seed":42,"created_unix_seconds":0,"last_played_unix_seconds":0,"generator_version":2,"content_version":1,"files":["../outside"]}]})",
       }) {
    files.files["saves/worlds.json"] = bad;
    CHECK_FALSE(catalog.load());
    REQUIRE(catalog.find(1) != nullptr);
    CHECK(catalog.find(1)->name == "Safe");
  }
  files.files["saves/worlds.json"] = durable;
  REQUIRE(catalog.load());
  files.files.erase("saves/worlds.json");
  REQUIRE(catalog.load());
  CHECK(catalog.worlds().empty());
}

TEST_CASE("world manifest: last-played order is deterministic and monotonic") {
  FakeFileSystem files;
  WorldCatalog catalog{files, "saves"};
  REQUIRE(catalog.create("One", kIdentity, 100, 1));
  REQUIRE(catalog.create("Two", kIdentity, 200, 2));
  REQUIRE(catalog.create("Three", kIdentity, 200, 3));
  REQUIRE(catalog.worlds().size() == 3);
  CHECK(catalog.worlds()[0].id == 2);
  CHECK(catalog.worlds()[1].id == 3);
  CHECK(catalog.mark_played(1, 300));
  CHECK(catalog.worlds()[0].id == 1);
  CHECK_FALSE(catalog.mark_played(1, 299));
  WorldCatalog loaded{files, "saves"};
  REQUIRE(loaded.load());
  CHECK(loaded.worlds()[0].id == 1);
}

TEST_CASE("world manifest: missing recorded files remain visible and retryable") {
  FakeFileSystem files;
  WorldCatalog catalog{files, "saves"};
  REQUIRE(catalog.create("Missing", kIdentity, 100, 1));
  REQUIRE(catalog.record_files(1, {"regions/r.0.0.vxr", "regions/r.0.0.vxr"}));
  CHECK(catalog.find(1)->files.size() == 2);
  CHECK(catalog.worlds().front().name == "Missing");
  CHECK(catalog.remove(1));
  CHECK(files.removed.size() == 2);
  CHECK(catalog.worlds().empty());
}

TEST_CASE("world manifest: failed delete preserves entry and unrelated files") {
  FakeFileSystem files;
  WorldCatalog catalog{files, "saves"};
  REQUIRE(catalog.create("Delete me", kIdentity, 100, 1));
  REQUIRE(catalog.record_files(1, {"regions/r.0.0.vxr"}));
  const std::string root = "saves/" + catalog.find(1)->path + "/";
  files.files[root + "session.json"] = "session";
  files.files[root + "regions/r.0.0.vxr"] = "region";
  files.files[root + "regions/unrecorded.vxr"] = "keep";
  files.files["saves/unrelated"] = "keep";
  const std::string before = files.files.at("saves/worlds.json");
  files.remove_failures = 1;
  CHECK_FALSE(catalog.remove(1));
  CHECK(catalog.find(1) != nullptr);
  CHECK(files.files.at("saves/worlds.json") == before);
  CHECK(files.files.at(root + "regions/r.0.0.vxr") == "region");
  CHECK(catalog.remove(1));
  CHECK_FALSE(files.files.contains(root + "session.json"));
  CHECK(files.files.at(root + "regions/unrecorded.vxr") == "keep");
  CHECK(files.files.at("saves/unrelated") == "keep");
  CHECK(files.files.contains("saves/worlds.json"));
}

TEST_CASE("world manifest: record-files validation cannot redirect deletion") {
  FakeFileSystem files;
  WorldCatalog catalog{files, "saves"};
  REQUIRE(catalog.create("Safe", kIdentity, 100, 1));
  const std::string before = files.files.at("saves/worlds.json");
  for (const std::string& path : {"", "/absolute", "../outside", "a//b",
                                  "a/./b", "a/../b", "C:/outside", "a\\b"}) {
    CHECK_FALSE(catalog.record_files(1, {path}));
  }
  CHECK(files.files.at("saves/worlds.json") == before);
  CHECK(voxel::persistence::safe_world_relative_path("regions/r.-1.2.vxr"));
}

}  // namespace
