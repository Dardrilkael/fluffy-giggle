// T3.7: stable world identity and title-screen lifecycle. The manifest is the
// directory index: FileSystem deliberately gains no enumeration or recursive
// deletion verb. All paths are relative to the caller-owned save root.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include <ws/core/result.hpp>
#include <ws/settings/filesystem.hpp>
#include <ws/settings/json.hpp>

#include "persistence/world_identity.hpp"

namespace voxel::persistence {

using WorldId = std::uint64_t;
inline constexpr std::int64_t kWorldManifestVersion = 1;

struct WorldEntry {
  WorldId id = 0;
  std::string name;
  std::string path;
  std::uint32_t seed = 0;
  std::int64_t created_unix_seconds = 0;
  std::int64_t last_played_unix_seconds = 0;
  std::uint32_t generator_version = 0;
  std::uint32_t content_version = 0;
  std::vector<std::string> files;
  ws::settings::json::Object retained{};
};

struct WorldManifest {
  std::vector<WorldEntry> worlds;
  ws::settings::json::Object retained{};
};

[[nodiscard]] std::string world_directory(WorldId id);
[[nodiscard]] WorldId make_world_id();
[[nodiscard]] ws::core::Result<std::string> normalized_world_name(
    std::string_view name);
[[nodiscard]] bool safe_world_relative_path(std::string_view path) noexcept;

[[nodiscard]] ws::core::Result<WorldManifest> decode_world_manifest(
    std::string_view bytes);
[[nodiscard]] ws::core::Result<std::string> encode_world_manifest(
    const WorldManifest& manifest);

// Disk-worker composition: reload, merge and atomically save without sharing a
// catalog object between threads. Missing/corrupt manifests are hard errors;
// this never invents a replacement index around an existing world.
[[nodiscard]] ws::core::Status update_world_file_inventory(
    ws::settings::FileSystem& files, std::string_view manifest_path,
    WorldId id, const std::vector<std::string>& paths);

class WorldCatalog {
 public:
  WorldCatalog(ws::settings::FileSystem& files, std::string save_root);

  // A missing manifest is an empty catalog. Malformed/newer files preserve both
  // their bytes and the previously loaded in-memory catalog.
  [[nodiscard]] ws::core::Status load();
  [[nodiscard]] const std::vector<WorldEntry>& worlds() const noexcept {
    return worlds_;
  }
  [[nodiscard]] const WorldEntry* find(WorldId id) const noexcept;

  // Creation records session.json before any terrain is generated. The ID is
  // supplied so deterministic callers/tests can retry a collision explicitly.
  // A nonempty path is for non-moving import of an existing seed-derived save.
  [[nodiscard]] ws::core::Result<WorldEntry> create(
      std::string_view name, WorldIdentity identity,
      std::int64_t created_unix_seconds, WorldId id,
      std::string path = {});
  [[nodiscard]] ws::core::Status rename(WorldId id, std::string_view name);
  [[nodiscard]] ws::core::Status mark_played(
      WorldId id, std::int64_t played_unix_seconds);
  [[nodiscard]] ws::core::Status record_files(
      WorldId id, const std::vector<std::string>& files);

  // Removes only this entry's recorded files. It never recursively removes a
  // directory and never derives deletion targets from a display name or seed.
  // A failure leaves the catalog entry present for inspection/retry.
  [[nodiscard]] ws::core::Status remove(WorldId id);

 private:
  [[nodiscard]] ws::core::Status save() const;
  [[nodiscard]] std::string manifest_path() const;

  ws::settings::FileSystem& files_;
  std::string save_root_;
  std::vector<WorldEntry> worlds_;
  ws::settings::json::Object retained_{};
};

}  // namespace voxel::persistence
