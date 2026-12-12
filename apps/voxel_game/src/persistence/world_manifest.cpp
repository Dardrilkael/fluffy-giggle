#include "persistence/world_manifest.hpp"

#include <algorithm>
#include <cctype>
#include <iomanip>
#include <limits>
#include <random>
#include <sstream>
#include <utility>

#include <ws/settings/errors.hpp>

namespace voxel::persistence {
namespace {

namespace json = ws::settings::json;
using ws::core::Result;

[[nodiscard]] ws::core::unexpected<ws::core::Error> invalid(
    std::string message) {
  return ws::settings::fail(ws::settings::SettingsError::invalid_argument,
                            "world manifest: " + std::move(message));
}

[[nodiscard]] ws::core::unexpected<ws::core::Error> corrupt(
    std::string message) {
  return ws::settings::fail(ws::settings::SettingsError::corrupt_file,
                            "world manifest: " + std::move(message));
}

[[nodiscard]] Result<std::int64_t> integer(const json::Object& object,
                                           std::string_view key) {
  const json::Value* value = object.find(key);
  if (value == nullptr || !value->is_integer()) {
    return corrupt(std::string{key} + " must be an integer");
  }
  return value->get_integer();
}

[[nodiscard]] Result<std::string> text(const json::Object& object,
                                       std::string_view key) {
  const json::Value* value = object.find(key);
  if (value == nullptr || !value->is_text()) {
    return corrupt(std::string{key} + " must be text");
  }
  return *value->as_text();
}

[[nodiscard]] std::string folded_name(std::string_view name) {
  std::string folded{name};
  for (char& c : folded) {
    const auto byte = static_cast<unsigned char>(c);
    if (byte < 0x80) c = static_cast<char>(std::tolower(byte));
  }
  return folded;
}

[[nodiscard]] std::string id_text(WorldId id) {
  std::ostringstream out;
  out << std::hex << std::setfill('0') << std::setw(16) << id;
  return std::move(out).str();
}

[[nodiscard]] ws::core::Status validate_entry(const WorldEntry& entry) {
  if (entry.id == 0 ||
      entry.id > static_cast<WorldId>(std::numeric_limits<std::int64_t>::max())) {
    return invalid("world ID must be a positive signed-64-bit integer");
  }
  WS_TRY_ASSIGN(const auto name, normalized_world_name(entry.name));
  if (name != entry.name) return invalid("world name is not normalized");
  if (!safe_world_relative_path(entry.path) || entry.path.empty()) {
    return invalid("world path must stay relative to the save root");
  }
  if (entry.created_unix_seconds < 0 || entry.last_played_unix_seconds < 0) {
    return invalid("world timestamps must be nonnegative");
  }
  if (entry.generator_version == 0 || entry.content_version == 0) {
    return invalid("generator and content versions must be positive");
  }
  for (const std::string& file : entry.files) {
    if (!safe_world_relative_path(file)) {
      return invalid("recorded file path is unsafe: " + file);
    }
  }
  return {};
}

[[nodiscard]] ws::core::Status validate_manifest(const WorldManifest& manifest) {
  for (std::size_t i = 0; i < manifest.worlds.size(); ++i) {
    const WorldEntry& entry = manifest.worlds[i];
    WS_TRY(validate_entry(entry));
    for (std::size_t j = 0; j < i; ++j) {
      const WorldEntry& previous = manifest.worlds[j];
      if (entry.id == previous.id) return invalid("duplicate world ID");
      if (folded_name(entry.name) == folded_name(previous.name)) {
        return invalid("duplicate world name: " + entry.name);
      }
      if (entry.path == previous.path) return invalid("duplicate world path");
    }
  }
  return {};
}

void last_played_first(std::vector<WorldEntry>& worlds) {
  std::stable_sort(worlds.begin(), worlds.end(),
                   [](const WorldEntry& a, const WorldEntry& b) {
                     if (a.last_played_unix_seconds !=
                         b.last_played_unix_seconds) {
                       return a.last_played_unix_seconds >
                              b.last_played_unix_seconds;
                     }
                     return a.id < b.id;
                   });
}

[[nodiscard]] std::string join_path(std::string_view root,
                                    std::string_view relative) {
  if (root.empty()) return std::string{relative};
  std::string result{root};
  if (result.back() != '/') result.push_back('/');
  result += relative;
  return result;
}

}  // namespace

std::string world_directory(WorldId id) { return "worlds/" + id_text(id); }

WorldId make_world_id() {
  std::random_device random;
  for (;;) {
    const auto high = static_cast<WorldId>(random());
    const auto low = static_cast<WorldId>(random());
    const WorldId id = ((high << 32) | low) &
                       static_cast<WorldId>(
                           std::numeric_limits<std::int64_t>::max());
    if (id != 0) return id;
  }
}

Result<std::string> normalized_world_name(std::string_view name) {
  const auto whitespace = [](unsigned char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
  };
  while (!name.empty() && whitespace(static_cast<unsigned char>(name.front()))) {
    name.remove_prefix(1);
  }
  while (!name.empty() && whitespace(static_cast<unsigned char>(name.back()))) {
    name.remove_suffix(1);
  }
  if (name.empty()) return invalid("world name is empty");
  if (name.size() > 64) return invalid("world name exceeds 64 UTF-8 bytes");
  for (const unsigned char c : name) {
    if (c < 0x20 || c == 0x7f) return invalid("world name contains a control character");
  }
  return std::string{name};
}

bool safe_world_relative_path(std::string_view path) noexcept {
  if (path.empty() || path.front() == '/' || path.back() == '/' ||
      path.find('\\') != std::string_view::npos ||
      path.find(':') != std::string_view::npos) {
    return false;
  }
  std::size_t begin = 0;
  while (begin < path.size()) {
    const std::size_t slash = path.find('/', begin);
    const std::size_t end = slash == std::string_view::npos ? path.size() : slash;
    const std::string_view segment = path.substr(begin, end - begin);
    if (segment.empty() || segment == "." || segment == "..") return false;
    for (const unsigned char c : segment) {
      if (c < 0x20 || c == 0x7f) return false;
    }
    begin = end + 1;
  }
  return true;
}

Result<WorldManifest> decode_world_manifest(std::string_view bytes) {
  auto parsed = json::parse(bytes);
  if (!parsed) return ws::core::unexpected<ws::core::Error>(parsed.error());
  if (!parsed->is_object()) return corrupt("root must be an object");
  const json::Object& root = *parsed->as_object();
  WS_TRY_ASSIGN(const auto version, integer(root, "version"));
  if (version != kWorldManifestVersion) {
    return corrupt("unsupported manifest version " + std::to_string(version));
  }
  const json::Value* list = root.find("worlds");
  if (list == nullptr || !list->is_array()) {
    return corrupt("worlds must be an array");
  }

  WorldManifest result;
  result.retained = root;
  for (const json::Value& item : *list->as_array()) {
    if (!item.is_object()) return corrupt("world entries must be objects");
    const json::Object& object = *item.as_object();
    WorldEntry entry;
    entry.retained = object;
    WS_TRY_ASSIGN(const auto id, integer(object, "id"));
    WS_TRY_ASSIGN(const auto seed, integer(object, "seed"));
    WS_TRY_ASSIGN(const auto generator, integer(object, "generator_version"));
    WS_TRY_ASSIGN(const auto content, integer(object, "content_version"));
    if (id <= 0 || seed < 0 ||
        seed > std::numeric_limits<std::uint32_t>::max() || generator <= 0 ||
        generator > std::numeric_limits<std::uint32_t>::max() || content <= 0 ||
        content > std::numeric_limits<std::uint32_t>::max()) {
      return corrupt("world identity integer is out of range");
    }
    entry.id = static_cast<WorldId>(id);
    entry.seed = static_cast<std::uint32_t>(seed);
    entry.generator_version = static_cast<std::uint32_t>(generator);
    entry.content_version = static_cast<std::uint32_t>(content);
    WS_TRY_ASSIGN(entry.name, text(object, "name"));
    WS_TRY_ASSIGN(entry.path, text(object, "path"));
    WS_TRY_ASSIGN(entry.created_unix_seconds,
                  integer(object, "created_unix_seconds"));
    WS_TRY_ASSIGN(entry.last_played_unix_seconds,
                  integer(object, "last_played_unix_seconds"));
    const json::Value* files = object.find("files");
    if (files == nullptr || !files->is_array()) {
      return corrupt("world files must be an array");
    }
    for (const json::Value& file : *files->as_array()) {
      if (!file.is_text()) return corrupt("world file paths must be text");
      entry.files.push_back(*file.as_text());
    }
    result.worlds.push_back(std::move(entry));
  }
  WS_TRY(validate_manifest(result));
  last_played_first(result.worlds);
  return result;
}

Result<std::string> encode_world_manifest(const WorldManifest& manifest) {
  WS_TRY(validate_manifest(manifest));
  json::Object root = manifest.retained;
  root.set("version", json::Value::integer(kWorldManifestVersion));
  json::Array list;
  for (const WorldEntry& entry : manifest.worlds) {
    json::Object object = entry.retained;
    object.set("id", json::Value::integer(static_cast<std::int64_t>(entry.id)));
    object.set("name", json::Value::text(entry.name));
    object.set("path", json::Value::text(entry.path));
    object.set("seed", json::Value::integer(entry.seed));
    object.set("created_unix_seconds",
               json::Value::integer(entry.created_unix_seconds));
    object.set("last_played_unix_seconds",
               json::Value::integer(entry.last_played_unix_seconds));
    object.set("generator_version",
               json::Value::integer(entry.generator_version));
    object.set("content_version", json::Value::integer(entry.content_version));
    json::Array files;
    for (const std::string& file : entry.files) {
      files.push_back(json::Value::text(file));
    }
    object.set("files", json::Value::array(std::move(files)));
    list.push_back(json::Value::object(std::move(object)));
  }
  root.set("worlds", json::Value::array(std::move(list)));
  return json::write(json::Value::object(std::move(root)));
}

WorldCatalog::WorldCatalog(ws::settings::FileSystem& files,
                           std::string save_root)
    : files_(files), save_root_(std::move(save_root)) {}

ws::core::Status update_world_file_inventory(
    ws::settings::FileSystem& files, std::string_view manifest_path,
    WorldId id, const std::vector<std::string>& paths) {
  const std::size_t slash = manifest_path.find_last_of("/\\");
  const std::string root = slash == std::string_view::npos
                               ? std::string{}
                               : std::string{manifest_path.substr(0, slash)};
  WorldCatalog catalog{files, root};
  WS_TRY(catalog.load());
  return catalog.record_files(id, paths);
}

ws::core::Status WorldCatalog::load() {
  if (!files_.exists(manifest_path())) {
    worlds_.clear();
    retained_ = {};
    return {};
  }
  auto bytes = files_.read(manifest_path());
  if (!bytes) return ws::core::unexpected<ws::core::Error>(bytes.error());
  auto decoded = decode_world_manifest(*bytes);
  if (!decoded) return ws::core::unexpected<ws::core::Error>(decoded.error());
  worlds_ = std::move(decoded->worlds);
  retained_ = std::move(decoded->retained);
  return {};
}

const WorldEntry* WorldCatalog::find(WorldId id) const noexcept {
  const auto found = std::find_if(
      worlds_.begin(), worlds_.end(),
      [id](const WorldEntry& entry) { return entry.id == id; });
  return found == worlds_.end() ? nullptr : &*found;
}

Result<WorldEntry> WorldCatalog::create(std::string_view name,
                                        WorldIdentity identity,
                                        std::int64_t created_unix_seconds,
                                        WorldId id, std::string path) {
  WS_TRY_ASSIGN(auto normalized, normalized_world_name(name));
  WorldEntry entry;
  entry.id = id;
  entry.name = std::move(normalized);
  entry.path = path.empty() ? world_directory(id) : std::move(path);
  entry.seed = identity.seed;
  entry.created_unix_seconds = created_unix_seconds;
  entry.last_played_unix_seconds = created_unix_seconds;
  entry.generator_version = identity.generator_version;
  entry.content_version = identity.content_version;
  entry.files = {"session.json"};
  WS_TRY(validate_entry(entry));
  if (find(id) != nullptr) return invalid("world ID already exists");
  if (std::any_of(worlds_.begin(), worlds_.end(), [&](const WorldEntry& other) {
        return folded_name(other.name) == folded_name(entry.name);
      })) {
    return invalid("world name already exists");
  }
  if (std::any_of(worlds_.begin(), worlds_.end(), [&](const WorldEntry& other) {
        return other.path == entry.path;
      })) {
    return invalid("world path already exists");
  }
  worlds_.push_back(entry);
  last_played_first(worlds_);
  if (const auto saved = save(); !saved) {
    worlds_.erase(std::find_if(worlds_.begin(), worlds_.end(),
                               [id](const WorldEntry& other) {
                                 return other.id == id;
                               }));
    return ws::core::unexpected<ws::core::Error>(saved.error());
  }
  return entry;
}

ws::core::Status WorldCatalog::rename(WorldId id, std::string_view name) {
  WS_TRY_ASSIGN(auto normalized, normalized_world_name(name));
  auto found = std::find_if(worlds_.begin(), worlds_.end(),
                            [id](const WorldEntry& entry) {
                              return entry.id == id;
                            });
  if (found == worlds_.end()) return invalid("world ID does not exist");
  if (std::any_of(worlds_.begin(), worlds_.end(), [&](const WorldEntry& entry) {
        return entry.id != id &&
               folded_name(entry.name) == folded_name(normalized);
      })) {
    return invalid("world name already exists");
  }
  const std::string previous = found->name;
  found->name = std::move(normalized);
  if (const auto saved = save(); !saved) {
    found->name = previous;
    return saved;
  }
  return {};
}

ws::core::Status WorldCatalog::mark_played(WorldId id,
                                           std::int64_t played_unix_seconds) {
  auto found = std::find_if(worlds_.begin(), worlds_.end(),
                            [id](const WorldEntry& entry) {
                              return entry.id == id;
                            });
  if (found == worlds_.end()) return invalid("world ID does not exist");
  if (played_unix_seconds < found->last_played_unix_seconds) {
    return invalid("last-played time cannot move backwards");
  }
  const std::vector<WorldEntry> previous = worlds_;
  found->last_played_unix_seconds = played_unix_seconds;
  last_played_first(worlds_);
  if (const auto saved = save(); !saved) {
    worlds_ = previous;
    return saved;
  }
  return {};
}

ws::core::Status WorldCatalog::record_files(
    WorldId id, const std::vector<std::string>& files) {
  auto found = std::find_if(worlds_.begin(), worlds_.end(),
                            [id](const WorldEntry& entry) {
                              return entry.id == id;
                            });
  if (found == worlds_.end()) return invalid("world ID does not exist");
  for (const std::string& file : files) {
    if (!safe_world_relative_path(file)) return invalid("unsafe recorded file");
  }
  std::vector<std::string> updated = found->files;
  for (const std::string& file : files) {
    if (std::find(updated.begin(), updated.end(), file) == updated.end()) {
      updated.push_back(file);
    }
  }
  if (updated == found->files) return {};
  const std::vector<std::string> previous = found->files;
  found->files = std::move(updated);
  if (const auto saved = save(); !saved) {
    found->files = previous;
    return saved;
  }
  return {};
}

ws::core::Status WorldCatalog::remove(WorldId id) {
  const auto found = std::find_if(worlds_.begin(), worlds_.end(),
                                  [id](const WorldEntry& entry) {
                                    return entry.id == id;
                                  });
  if (found == worlds_.end()) return invalid("world ID does not exist");
  const std::string root = join_path(save_root_, found->path);
  for (const std::string& file : found->files) {
    if (!safe_world_relative_path(file)) return invalid("unsafe recorded file");
    if (!files_.remove(join_path(root, file))) {
      return ws::settings::fail(ws::settings::SettingsError::io_failed,
                                "world delete: could not remove " + file);
    }
  }
  const std::vector<WorldEntry> previous = worlds_;
  worlds_.erase(found);
  if (const auto saved = save(); !saved) {
    worlds_ = previous;
    return ws::core::unexpected<ws::core::Error>(saved.error());
  }
  return {};
}

ws::core::Status WorldCatalog::save() const {
  auto bytes = encode_world_manifest({worlds_, retained_});
  if (!bytes) return ws::core::unexpected<ws::core::Error>(bytes.error());
  return files_.write(manifest_path(), *bytes);
}

std::string WorldCatalog::manifest_path() const {
  return join_path(save_root_, "worlds.json");
}

}  // namespace voxel::persistence
