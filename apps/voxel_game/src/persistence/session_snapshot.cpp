#include "persistence/session_snapshot.hpp"

#include <cmath>
#include <limits>
#include <utility>

#include <ws/settings/migration.hpp>

#include "tool_defs.hpp"

namespace voxel::persistence {
namespace {

namespace json = ws::settings::json;
using ws::core::Result;
using ws::physics3d::CharacterPose;

[[nodiscard]] ws::core::unexpected<ws::core::Error> invalid(
    std::string message) {
  return ws::settings::fail(ws::settings::SettingsError::corrupt_file,
                            "session: " + std::move(message));
}

[[nodiscard]] Result<std::int64_t> integer(const json::Object& object,
                                           std::string_view key) {
  const json::Value* value = object.find(key);
  if (value == nullptr || !value->is_integer()) {
    return invalid(std::string{key} + " must be an integer");
  }
  return value->get_integer();
}

[[nodiscard]] Result<double> number(const json::Object& object,
                                    std::string_view key) {
  const json::Value* value = object.find(key);
  if (value == nullptr) return invalid(std::string{key} + " is missing");
  if (value->is_real()) return value->get_real();
  if (value->is_integer()) {
    const auto parsed = value->get_integer();
    if (!parsed) return ws::core::unexpected<ws::core::Error>(parsed.error());
    return static_cast<double>(*parsed);
  }
  return invalid(std::string{key} + " must be numeric");
}

[[nodiscard]] bool finite_vec(const ws::math::Vec3& value) noexcept {
  return std::isfinite(value.x) && std::isfinite(value.y) &&
         std::isfinite(value.z);
}

[[nodiscard]] bool valid_pose(const CharacterPose& pose) noexcept {
  constexpr float kPitchLimit = 1.5533f;
  return finite_vec(pose.position) && finite_vec(pose.velocity) &&
         std::isfinite(pose.yaw_radians) &&
         std::isfinite(pose.pitch_radians) &&
         pose.pitch_radians >= -kPitchLimit &&
         pose.pitch_radians <= kPitchLimit;
}

[[nodiscard]] bool valid_settings(const Settings& settings) noexcept {
  return std::isfinite(settings.mouse_sensitivity) &&
         settings.mouse_sensitivity >= 0.0001f &&
         settings.mouse_sensitivity <= 0.1f &&
         std::isfinite(settings.fov_degrees) &&
         settings.fov_degrees >= 30.0f && settings.fov_degrees <= 150.0f &&
         std::isfinite(settings.render_distance) &&
         settings.render_distance >= 16.0f &&
         settings.render_distance <= 2048.0f &&
         (settings.language == Language::english ||
          settings.language == Language::portuguese_brazil) &&
         std::isfinite(settings.ui_scale) && settings.ui_scale >= 0.75f &&
         settings.ui_scale <= 2.0f &&
         (settings.color_palette == ColorPalette::standard ||
          settings.color_palette == ColorPalette::colorblind_safe);
}

[[nodiscard]] bool valid_stack(const ItemStack& stack) noexcept {
  const auto item = static_cast<std::size_t>(stack.item);
  if (item >= kItemCount || stack.count > kMaxStack) return false;
  if (stack.count == 0) {
    return stack.item == Item{} && stack.wear == 0;
  }
  if (is_tool_item(stack.item)) {
    return stack.count == 1 && stack.wear < max_wear_of(stack.item);
  }
  return stack.wear == 0;
}

[[nodiscard]] Result<CharacterPose> decode_pose(const json::Object& object) {
  const json::Value* position_value = object.find("position");
  const json::Value* velocity_value = object.find("velocity");
  if (position_value == nullptr || !position_value->is_object() ||
      velocity_value == nullptr || !velocity_value->is_object()) {
    return invalid("player position and velocity must be objects");
  }
  const json::Object& position = *position_value->as_object();
  const json::Object& velocity = *velocity_value->as_object();
  CharacterPose pose;
  WS_TRY_ASSIGN(auto px, number(position, "x"));
  WS_TRY_ASSIGN(auto py, number(position, "y"));
  WS_TRY_ASSIGN(auto pz, number(position, "z"));
  WS_TRY_ASSIGN(auto vx, number(velocity, "x"));
  WS_TRY_ASSIGN(auto vy, number(velocity, "y"));
  WS_TRY_ASSIGN(auto vz, number(velocity, "z"));
  WS_TRY_ASSIGN(auto yaw, number(object, "yaw_radians"));
  WS_TRY_ASSIGN(auto pitch, number(object, "pitch_radians"));
  pose.position = {static_cast<float>(px), static_cast<float>(py),
                   static_cast<float>(pz)};
  pose.velocity = {static_cast<float>(vx), static_cast<float>(vy),
                   static_cast<float>(vz)};
  pose.yaw_radians = static_cast<float>(yaw);
  pose.pitch_radians = static_cast<float>(pitch);
  return pose;
}

[[nodiscard]] ws::core::Status optional_bool(const json::Object& object,
                                              std::string_view key,
                                              bool& output) {
  const json::Value* value = object.find(key);
  if (value == nullptr) return {};
  if (!value->is_bool()) {
    return invalid("settings." + std::string{key} + " must be boolean");
  }
  output = value->get_bool().value();
  return {};
}

[[nodiscard]] Result<Settings> decode_settings(const json::Object& object) {
  Settings settings;
  WS_TRY_ASSIGN(auto sensitivity, number(object, "mouse_sensitivity"));
  WS_TRY_ASSIGN(auto fov, number(object, "fov_degrees"));
  WS_TRY_ASSIGN(auto distance, number(object, "render_distance"));
  settings.mouse_sensitivity = static_cast<float>(sensitivity);
  settings.fov_degrees = static_cast<float>(fov);
  settings.render_distance = static_cast<float>(distance);
  if (const json::Value* language = object.find("language")) {
    if (!language->is_text()) return invalid("settings.language must be text");
    const std::string_view value = *language->as_text();
    if (value == "en") {
      settings.language = Language::english;
    } else if (value == "pt_BR") {
      settings.language = Language::portuguese_brazil;
    } else {
      return invalid("settings.language is not supported");
    }
  }
  if (const json::Value* ui_scale = object.find("ui_scale")) {
    WS_TRY_ASSIGN(auto scale, number(object, "ui_scale"));
    settings.ui_scale = static_cast<float>(scale);
  }
  if (const json::Value* palette = object.find("color_palette")) {
    if (!palette->is_text()) {
      return invalid("settings.color_palette must be text");
    }
    const std::string_view value = *palette->as_text();
    if (value == "standard") {
      settings.color_palette = ColorPalette::standard;
    } else if (value == "colorblind_safe") {
      settings.color_palette = ColorPalette::colorblind_safe;
    } else {
      return invalid("settings.color_palette is not supported");
    }
  }
  WS_TRY(optional_bool(object, "captions", settings.captions));
  WS_TRY(optional_bool(object, "reduced_motion", settings.reduced_motion));
  WS_TRY(optional_bool(object, "toggle_mining", settings.toggle_mining));
  WS_TRY(optional_bool(object, "toggle_sprint", settings.toggle_sprint));
  if (!valid_settings(settings)) return invalid("settings are out of range");
  return settings;
}

[[nodiscard]] Result<ItemStack> decode_stack(const json::Value& value) {
  if (!value.is_object()) return invalid("inventory slots must be objects");
  const json::Object& object = *value.as_object();
  WS_TRY_ASSIGN(auto item, integer(object, "item"));
  WS_TRY_ASSIGN(auto count, integer(object, "count"));
  WS_TRY_ASSIGN(auto wear, integer(object, "wear"));
  if (item < 0 || item >= static_cast<std::int64_t>(kItemCount) || count < 0 ||
      count > std::numeric_limits<std::uint16_t>::max() || wear < 0 ||
      wear > std::numeric_limits<std::uint16_t>::max()) {
    return invalid("inventory slot integer is out of range");
  }
  ItemStack stack{static_cast<Item>(item), static_cast<std::uint16_t>(count),
                  static_cast<std::uint16_t>(wear)};
  if (!valid_stack(stack)) return invalid("inventory slot is not canonical");
  return stack;
}

void set_vec(json::Object& object, const ws::math::Vec3& value) {
  object.set("x", json::Value::real(value.x));
  object.set("y", json::Value::real(value.y));
  object.set("z", json::Value::real(value.z));
}

[[nodiscard]] json::Object retained_object(const json::Object& root,
                                           std::string_view key) {
  const json::Value* value = root.find(key);
  return value != nullptr && value->is_object() ? *value->as_object()
                                                : json::Object{};
}

void write_settings(json::Object& object, const Settings& settings) {
  object.set("mouse_sensitivity",
             json::Value::real(settings.mouse_sensitivity));
  object.set("fov_degrees", json::Value::real(settings.fov_degrees));
  object.set("render_distance", json::Value::real(settings.render_distance));
  object.set("language", json::Value::text(
      settings.language == Language::portuguese_brazil ? "pt_BR" : "en"));
  object.set("ui_scale", json::Value::real(settings.ui_scale));
  object.set("color_palette", json::Value::text(
      settings.color_palette == ColorPalette::colorblind_safe
          ? "colorblind_safe" : "standard"));
  object.set("captions", json::Value::boolean(settings.captions));
  object.set("reduced_motion", json::Value::boolean(settings.reduced_motion));
  object.set("toggle_mining", json::Value::boolean(settings.toggle_mining));
  object.set("toggle_sprint", json::Value::boolean(settings.toggle_sprint));
}

[[nodiscard]] json::Object default_settings_document() {
  json::Object object;
  write_settings(object, Settings{});
  return object;
}

[[nodiscard]] json::Array empty_inventory_document() {
  json::Array slots(kInventorySize);
  for (json::Value& slot : slots) {
    json::Object object;
    object.set("item", json::Value::integer(0));
    object.set("count", json::Value::integer(0));
    object.set("wear", json::Value::integer(0));
    slot = json::Value::object(std::move(object));
  }
  return slots;
}

}  // namespace

SessionSnapshot default_session_snapshot(WorldIdentity identity) {
  SessionSnapshot snapshot;
  snapshot.identity = identity;
  return snapshot;
}

Result<SessionSnapshot> decode_session(std::string_view bytes,
                                       WorldIdentity expected_identity) {
  auto parsed = json::parse(bytes);
  if (!parsed) return ws::core::unexpected<ws::core::Error>(parsed.error());

  ws::settings::Migrations migrations;
  WS_TRY(migrations.add(1, [](json::Value& document) -> ws::core::Status {
    json::Object* root = document.as_object();
    if (root == nullptr) return invalid("migration root is not an object");
    if (root->find("world_name") == nullptr) {
      root->set("world_name", json::Value::text("World"));
    }
    if (root->find("created_unix_seconds") == nullptr) {
      root->set("created_unix_seconds", json::Value::integer(0));
    }
    if (root->find("game_time_seconds") == nullptr) {
      root->set("game_time_seconds", json::Value::real(0.0));
    }
    if (root->find("hotbar_slot") == nullptr) {
      root->set("hotbar_slot", json::Value::integer(0));
    }
    if (root->find("settings") == nullptr) {
      root->set("settings",
                json::Value::object(default_settings_document()));
    }
    if (root->find("inventory") == nullptr) {
      root->set("inventory", json::Value::array(empty_inventory_document()));
    }
    // Identity-only v1 has no player pose. The owner selects a safe spawn.
    return {};
  }));
  WS_TRY(migrations.run(*parsed, kSessionDocumentVersion));
  const json::Object& root = *parsed->as_object();

  WS_TRY_ASSIGN(auto seed, integer(root, "seed"));
  WS_TRY_ASSIGN(auto generator, integer(root, "generator_version"));
  WS_TRY_ASSIGN(auto content, integer(root, "content_version"));
  if (seed < 0 || seed > std::numeric_limits<std::uint32_t>::max() ||
      generator < 0 ||
      generator > std::numeric_limits<std::uint32_t>::max() || content < 0 ||
      content > std::numeric_limits<std::uint32_t>::max()) {
    return invalid("world identity integer is out of range");
  }
  if (static_cast<std::uint32_t>(seed) != expected_identity.seed ||
      static_cast<std::uint32_t>(generator) !=
          expected_identity.generator_version ||
      static_cast<std::uint32_t>(content) != expected_identity.content_version) {
    return invalid("world identity does not match the active generator/content");
  }

  SessionSnapshot snapshot = default_session_snapshot(expected_identity);
  const json::Value* name = root.find("world_name");
  if (name == nullptr || !name->is_text() || name->as_text()->empty() ||
      name->as_text()->size() > 256) {
    return invalid("world_name must be a nonempty string of at most 256 bytes");
  }
  snapshot.world_name = *name->as_text();
  WS_TRY_ASSIGN(auto created, integer(root, "created_unix_seconds"));
  snapshot.created_unix_seconds = created;
  if (snapshot.created_unix_seconds < 0) {
    return invalid("created_unix_seconds must not be negative");
  }
  WS_TRY_ASSIGN(auto game_time, number(root, "game_time_seconds"));
  snapshot.game_time_seconds = game_time;
  if (!std::isfinite(snapshot.game_time_seconds) ||
      snapshot.game_time_seconds < 0.0) {
    return invalid("game_time_seconds must be finite and nonnegative");
  }
  WS_TRY_ASSIGN(auto hotbar, integer(root, "hotbar_slot"));
  if (hotbar < 0 || hotbar >= static_cast<std::int64_t>(kHotbarSize)) {
    return invalid("hotbar_slot is out of range");
  }
  snapshot.hotbar_slot = static_cast<int>(hotbar);

  const json::Value* settings = root.find("settings");
  if (settings == nullptr || !settings->is_object()) {
    return invalid("settings must be an object");
  }
  WS_TRY_ASSIGN(auto decoded_settings, decode_settings(*settings->as_object()));
  snapshot.settings = decoded_settings;

  const json::Value* inventory = root.find("inventory");
  if (inventory == nullptr || !inventory->is_array() ||
      inventory->as_array()->size() != kInventorySize) {
    return invalid("inventory must contain exactly 27 slots");
  }
  for (std::size_t index = 0; index < kInventorySize; ++index) {
    WS_TRY_ASSIGN(auto stack, decode_stack((*inventory->as_array())[index]));
    snapshot.inventory[index] = stack;
  }

  if (const json::Value* player = root.find("player")) {
    if (!player->is_object()) return invalid("player must be an object");
    auto pose = decode_pose(*player->as_object());
    if (!pose) return ws::core::unexpected<ws::core::Error>(pose.error());
    if (valid_pose(*pose)) snapshot.player = *pose;
    // A valid JSON pose with unsafe/nonfinite-after-narrowing values is absent,
    // not a replacement for the other valid session state. Safe spawn follows.
  }
  snapshot.retained = root;
  return snapshot;
}

Result<std::string> encode_session(const SessionSnapshot& snapshot) {
  if (snapshot.world_name.empty() || snapshot.world_name.size() > 256 ||
      snapshot.created_unix_seconds < 0 ||
      !std::isfinite(snapshot.game_time_seconds) ||
      snapshot.game_time_seconds < 0.0 || snapshot.hotbar_slot < 0 ||
      snapshot.hotbar_slot >= static_cast<int>(kHotbarSize) ||
      !valid_settings(snapshot.settings) ||
      (snapshot.player && !valid_pose(*snapshot.player))) {
    return invalid("snapshot metadata, pose or settings are invalid");
  }
  for (const ItemStack& stack : snapshot.inventory) {
    if (!valid_stack(stack)) return invalid("snapshot inventory is not canonical");
  }

  json::Object root = snapshot.retained;
  root.set("version", json::Value::integer(kSessionDocumentVersion));
  root.set("seed", json::Value::integer(snapshot.identity.seed));
  root.set("generator_version",
           json::Value::integer(snapshot.identity.generator_version));
  root.set("content_version",
           json::Value::integer(snapshot.identity.content_version));
  root.set("world_name", json::Value::text(snapshot.world_name));
  root.set("created_unix_seconds",
           json::Value::integer(snapshot.created_unix_seconds));
  root.set("game_time_seconds",
           json::Value::real(snapshot.game_time_seconds));
  root.set("hotbar_slot", json::Value::integer(snapshot.hotbar_slot));

  json::Object settings = retained_object(root, "settings");
  write_settings(settings, snapshot.settings);
  root.set("settings", json::Value::object(std::move(settings)));

  json::Array inventory(kInventorySize);
  const json::Value* old_inventory = root.find("inventory");
  for (std::size_t index = 0; index < kInventorySize; ++index) {
    json::Object slot;
    if (old_inventory != nullptr && old_inventory->is_array() &&
        old_inventory->as_array()->size() == kInventorySize &&
        (*old_inventory->as_array())[index].is_object()) {
      slot = *(*old_inventory->as_array())[index].as_object();
    }
    const ItemStack& stack = snapshot.inventory[index];
    slot.set("item", json::Value::integer(static_cast<std::size_t>(stack.item)));
    slot.set("count", json::Value::integer(stack.count));
    slot.set("wear", json::Value::integer(stack.wear));
    inventory[index] = json::Value::object(std::move(slot));
  }
  root.set("inventory", json::Value::array(std::move(inventory)));

  if (snapshot.player) {
    json::Object player = retained_object(root, "player");
    json::Object position = retained_object(player, "position");
    json::Object velocity = retained_object(player, "velocity");
    set_vec(position, snapshot.player->position);
    set_vec(velocity, snapshot.player->velocity);
    player.set("position", json::Value::object(std::move(position)));
    player.set("velocity", json::Value::object(std::move(velocity)));
    player.set("yaw_radians",
               json::Value::real(snapshot.player->yaw_radians));
    player.set("pitch_radians",
               json::Value::real(snapshot.player->pitch_radians));
    root.set("player", json::Value::object(std::move(player)));
  } else {
    root.erase("player");
  }
  return json::write(json::Value::object(std::move(root)));
}

}  // namespace voxel::persistence
