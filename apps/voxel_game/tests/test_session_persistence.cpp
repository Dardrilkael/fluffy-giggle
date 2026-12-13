#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "persistence/session_snapshot.hpp"

#include <bit>
#include <cstdint>
#include <limits>
#include <string>

namespace {

using voxel::Item;
using voxel::ItemStack;
using voxel::kInventorySize;
using voxel::persistence::SessionSnapshot;
using voxel::persistence::WorldIdentity;
using voxel::persistence::decode_session;
using voxel::persistence::default_session_snapshot;
using voxel::persistence::encode_session;
using ws::physics3d::CharacterPose;
namespace json = ws::settings::json;

constexpr WorldIdentity kIdentity{42, 2, 1};

[[nodiscard]] bool same_bits(float a, float b) {
  return std::bit_cast<std::uint32_t>(a) == std::bit_cast<std::uint32_t>(b);
}

[[nodiscard]] SessionSnapshot complete_snapshot() {
  SessionSnapshot snapshot = default_session_snapshot(kIdentity);
  snapshot.world_name = "Watershed \xF0\x9F\x8C\x8A";
  snapshot.created_unix_seconds = 1765440000;
  snapshot.game_time_seconds = 1234567.125;
  snapshot.player = CharacterPose{{-17.25f, 81.5f, 2047.75f},
                                  {1.25f, -2.5f, 0.0625f},
                                  19.75f,
                                  -1.25f};
  snapshot.inventory[0] = ItemStack{Item::grass, 64, 0};
  snapshot.inventory[1] = ItemStack{Item::iron_pickaxe, 1, 17};
  snapshot.inventory[8] = ItemStack{Item::wooden_axe, 1, 1};
  snapshot.inventory[9] = ItemStack{Item::glass, 3, 0};
  snapshot.inventory[26] = ItemStack{Item::coal, 63, 0};
  snapshot.hotbar_slot = 8;
  snapshot.settings = {0.00375f, 93.0f, 192.0f,
                       voxel::Language::portuguese_brazil,
                       1.75f, voxel::ColorPalette::colorblind_safe,
                       true, true, true, true};
  return snapshot;
}

[[nodiscard]] json::Value parse(std::string_view bytes) {
  auto value = json::parse(bytes);
  REQUIRE(value.has_value());
  return std::move(*value);
}

[[nodiscard]] std::string with_changed_root(std::string bytes,
                                            std::string_view key,
                                            json::Value value) {
  auto document = parse(bytes);
  document.as_object()->set(std::string{key}, std::move(value));
  return json::write(std::move(document));
}

TEST_CASE("session: every version-2 field round trips exactly") {
  const SessionSnapshot expected = complete_snapshot();
  const auto bytes = encode_session(expected);
  REQUIRE(bytes.has_value());
  const auto actual = decode_session(*bytes, kIdentity);
  REQUIRE(actual.has_value());

  CHECK(actual->identity.seed == expected.identity.seed);
  CHECK(actual->identity.generator_version == 2);
  CHECK(actual->identity.content_version == 1);
  CHECK(actual->world_name == expected.world_name);
  CHECK(actual->created_unix_seconds == expected.created_unix_seconds);
  CHECK(actual->game_time_seconds == expected.game_time_seconds);
  CHECK(actual->hotbar_slot == expected.hotbar_slot);
  REQUIRE(actual->player.has_value());
  for (int axis = 0; axis < 3; ++axis) {
    CHECK(same_bits(actual->player->position[axis],
                    expected.player->position[axis]));
    CHECK(same_bits(actual->player->velocity[axis],
                    expected.player->velocity[axis]));
  }
  CHECK(same_bits(actual->player->yaw_radians, expected.player->yaw_radians));
  CHECK(same_bits(actual->player->pitch_radians,
                  expected.player->pitch_radians));
  for (std::size_t i = 0; i < kInventorySize; ++i) {
    CHECK(actual->inventory[i].item == expected.inventory[i].item);
    CHECK(actual->inventory[i].count == expected.inventory[i].count);
    CHECK(actual->inventory[i].wear == expected.inventory[i].wear);
  }
  CHECK(same_bits(actual->settings.mouse_sensitivity,
                  expected.settings.mouse_sensitivity));
  CHECK(same_bits(actual->settings.fov_degrees, expected.settings.fov_degrees));
  CHECK(same_bits(actual->settings.render_distance,
                  expected.settings.render_distance));
  CHECK(actual->settings.language == voxel::Language::portuguese_brazil);
  CHECK(same_bits(actual->settings.ui_scale, expected.settings.ui_scale));
  CHECK(actual->settings.color_palette == voxel::ColorPalette::colorblind_safe);
  CHECK(actual->settings.captions);
  CHECK(actual->settings.reduced_motion);
  CHECK(actual->settings.toggle_mining);
  CHECK(actual->settings.toggle_sprint);
  const auto document = parse(*bytes);
  CHECK(*document.as_object()->find("settings")->as_object()->find(
            "language")->as_text() == "pt_BR");
}

TEST_CASE("session: identity-only version 1 migrates without a fabricated pose") {
  const std::string v1 =
      R"({"version":1,"seed":42,"generator_version":2,"content_version":1,"future_extension":{"kept":true}})";
  const auto migrated = decode_session(v1, kIdentity);
  REQUIRE(migrated.has_value());
  CHECK(migrated->world_name == "World");
  CHECK(migrated->created_unix_seconds == 0);
  CHECK(migrated->game_time_seconds == 0.0);
  CHECK(migrated->hotbar_slot == 0);
  CHECK_FALSE(migrated->player.has_value());
  for (const ItemStack& slot : migrated->inventory) CHECK(slot.empty());

  const auto bytes = encode_session(*migrated);
  REQUIRE(bytes.has_value());
  const auto document = parse(*bytes);
  const auto& root = *document.as_object();
  CHECK(root.find("version")->get_integer() == 2);
  REQUIRE(root.find("future_extension") != nullptr);
  CHECK(root.find("future_extension")
            ->as_object()
            ->find("kept")
            ->get_bool().value());
}

TEST_CASE("session: unknown root and nested fields survive load and save") {
  SessionSnapshot snapshot = complete_snapshot();
  auto root = parse(R"({
    "future_root": {"answer": 42},
    "player": {"future_pose": "kept", "position": {"future_axis": 7},
               "velocity": {"future_velocity": true}},
    "settings": {"future_video": "kept"},
    "inventory": []
  })");
  auto& slots = *root.as_object()->find("inventory")->as_array();
  for (std::size_t i = 0; i < kInventorySize; ++i) {
    json::Object slot;
    slot.set("future_slot", json::Value::integer(static_cast<std::int64_t>(i)));
    slots.emplace_back(json::Value::object(std::move(slot)));
  }
  snapshot.retained = std::move(*root.as_object());

  const auto first = encode_session(snapshot);
  REQUIRE(first.has_value());
  const auto loaded = decode_session(*first, kIdentity);
  REQUIRE(loaded.has_value());
  const auto second = encode_session(*loaded);
  REQUIRE(second.has_value());
  const auto saved_document = parse(*second);
  const auto& saved = *saved_document.as_object();
  CHECK(saved.find("future_root")->as_object()->find("answer")->get_integer() ==
        42);
  CHECK(*saved.find("player")->as_object()->find("future_pose")->as_text() ==
        "kept");
  CHECK(saved.find("player")
            ->as_object()
            ->find("position")
            ->as_object()
            ->find("future_axis")
            ->get_integer() == 7);
  CHECK(saved.find("player")
            ->as_object()
            ->find("velocity")
            ->as_object()
            ->find("future_velocity")
            ->get_bool().value());
  CHECK(*saved.find("settings")->as_object()->find("future_video")->as_text() ==
        "kept");
  for (std::size_t i = 0; i < kInventorySize; ++i) {
    CHECK((*saved.find("inventory")->as_array())[i]
              .as_object()
              ->find("future_slot")
              ->get_integer() == static_cast<std::int64_t>(i));
  }
}

TEST_CASE("session: newer versions and incompatible identity are rejected") {
  const auto bytes = encode_session(complete_snapshot());
  REQUIRE(bytes.has_value());
  CHECK_FALSE(decode_session(
      with_changed_root(*bytes, "version", json::Value::integer(3)),
      kIdentity));
  CHECK_FALSE(decode_session(
      with_changed_root(*bytes, "generator_version", json::Value::integer(99)),
      kIdentity));
  CHECK_FALSE(decode_session(*bytes, WorldIdentity{43, 2, 1}));
}

TEST_CASE("session: malformed documents and noncanonical inventory fail closed") {
  const auto bytes = encode_session(complete_snapshot());
  REQUIRE(bytes.has_value());
  CHECK_FALSE(decode_session("{not json", kIdentity));
  CHECK_FALSE(decode_session("[]", kIdentity));
  CHECK_FALSE(decode_session(
      with_changed_root(*bytes, "world_name", json::Value::text("")),
      kIdentity));
  CHECK_FALSE(decode_session(
      with_changed_root(*bytes, "created_unix_seconds",
                        json::Value::integer(-1)),
      kIdentity));
  CHECK_FALSE(decode_session(
      with_changed_root(*bytes, "game_time_seconds", json::Value::real(-1.0)),
      kIdentity));
  CHECK_FALSE(decode_session(
      with_changed_root(*bytes, "hotbar_slot", json::Value::integer(9)),
      kIdentity));
  CHECK_FALSE(decode_session(
      with_changed_root(*bytes, "settings", json::Value::integer(1)),
      kIdentity));

  auto document = parse(*bytes);
  auto& slots = *document.as_object()->find("inventory")->as_array();
  slots.resize(26);
  CHECK_FALSE(decode_session(json::write(std::move(document)), kIdentity));

  document = parse(*bytes);
  document.as_object()
      ->find("inventory")
      ->as_array()
      ->at(1)
      .as_object()
      ->set("count", json::Value::integer(2));
  CHECK_FALSE(decode_session(json::write(std::move(document)), kIdentity));

  document = parse(*bytes);
  document.as_object()
      ->find("inventory")
      ->as_array()
      ->at(0)
      .as_object()
      ->set("wear", json::Value::integer(1));
  CHECK_FALSE(decode_session(json::write(std::move(document)), kIdentity));

  document = parse(*bytes);
  document.as_object()
      ->find("inventory")
      ->as_array()
      ->at(0)
      .as_object()
      ->set("count", json::Value::integer(65));
  CHECK_FALSE(decode_session(json::write(std::move(document)), kIdentity));
}

TEST_CASE("session: absent language keeps English and unsupported values fail") {
  const auto bytes = encode_session(complete_snapshot());
  REQUIRE(bytes.has_value());
  auto document = parse(*bytes);
  document.as_object()->find("settings")->as_object()->erase("language");
  const auto legacy = decode_session(json::write(std::move(document)), kIdentity);
  REQUIRE(legacy.has_value());
  CHECK(legacy->settings.language == voxel::Language::english);

  for (const json::Value& invalid : {json::Value::text("pt"),
                                     json::Value::text("pt-PT"),
                                     json::Value::integer(1)}) {
    document = parse(*bytes);
    document.as_object()->find("settings")->as_object()->set("language", invalid);
    CHECK_FALSE(decode_session(json::write(std::move(document)), kIdentity));
  }
}

TEST_CASE("session: accessibility fields are optional, strict and bounded") {
  const auto bytes = encode_session(complete_snapshot());
  REQUIRE(bytes.has_value());
  auto document = parse(*bytes);
  auto* settings = document.as_object()->find("settings")->as_object();
  for (const char* key : {"ui_scale", "color_palette", "captions",
                          "reduced_motion", "toggle_mining", "toggle_sprint"}) {
    settings->erase(key);
  }
  const auto legacy = decode_session(json::write(std::move(document)), kIdentity);
  REQUIRE(legacy.has_value());
  CHECK(legacy->settings.ui_scale == 1.0f);
  CHECK(legacy->settings.color_palette == voxel::ColorPalette::standard);
  CHECK_FALSE(legacy->settings.captions);
  CHECK_FALSE(legacy->settings.reduced_motion);
  CHECK_FALSE(legacy->settings.toggle_mining);
  CHECK_FALSE(legacy->settings.toggle_sprint);

  for (const char* key : {"captions", "reduced_motion", "toggle_mining",
                          "toggle_sprint"}) {
    document = parse(*bytes);
    document.as_object()->find("settings")->as_object()->set(
        key, json::Value::integer(1));
    CHECK_FALSE(decode_session(json::write(std::move(document)), kIdentity));
  }
  for (const json::Value& invalid : {json::Value::real(0.5),
                                     json::Value::real(2.25),
                                     json::Value::text("large")}) {
    document = parse(*bytes);
    document.as_object()->find("settings")->as_object()->set("ui_scale", invalid);
    CHECK_FALSE(decode_session(json::write(std::move(document)), kIdentity));
  }
  for (const json::Value& invalid : {json::Value::text("high_contrast"),
                                     json::Value::integer(1)}) {
    document = parse(*bytes);
    document.as_object()->find("settings")->as_object()->set(
        "color_palette", invalid);
    CHECK_FALSE(decode_session(json::write(std::move(document)), kIdentity));
  }
}

TEST_CASE("session: unsafe poses fall back without discarding other progress") {
  const auto bytes = encode_session(complete_snapshot());
  REQUIRE(bytes.has_value());
  for (const auto& change : {std::pair{"pitch_radians", 2.0},
                             std::pair{"yaw_radians", 1e300}}) {
    auto document = parse(*bytes);
    document.as_object()->find("player")->as_object()->set(
        change.first, json::Value::real(change.second));
    const auto loaded = decode_session(json::write(std::move(document)), kIdentity);
    REQUIRE(loaded.has_value());
    CHECK_FALSE(loaded->player.has_value());
    CHECK(loaded->game_time_seconds == 1234567.125);
    CHECK(loaded->inventory[1].wear == 17);
    CHECK(loaded->hotbar_slot == 8);
  }

  auto document = parse(*bytes);
  document.as_object()
      ->find("player")
      ->as_object()
      ->find("position")
      ->as_object()
      ->set("y", json::Value::real(1e300));
  const auto loaded = decode_session(json::write(std::move(document)), kIdentity);
  REQUIRE(loaded.has_value());
  CHECK_FALSE(loaded->player.has_value());
}

TEST_CASE("session: invalid live values never serialize as JSON null") {
  SessionSnapshot snapshot = complete_snapshot();
  snapshot.game_time_seconds = std::numeric_limits<double>::infinity();
  CHECK_FALSE(encode_session(snapshot));
  snapshot = complete_snapshot();
  snapshot.player->position.x = std::numeric_limits<float>::quiet_NaN();
  CHECK_FALSE(encode_session(snapshot));
  snapshot = complete_snapshot();
  snapshot.settings.fov_degrees = std::numeric_limits<float>::infinity();
  CHECK_FALSE(encode_session(snapshot));
  snapshot = complete_snapshot();
  snapshot.settings.ui_scale = std::numeric_limits<float>::quiet_NaN();
  CHECK_FALSE(encode_session(snapshot));
  snapshot = complete_snapshot();
  snapshot.settings.color_palette = static_cast<voxel::ColorPalette>(99);
  CHECK_FALSE(encode_session(snapshot));
  snapshot = complete_snapshot();
  snapshot.inventory[1].wear = std::numeric_limits<std::uint16_t>::max();
  CHECK_FALSE(encode_session(snapshot));
}

TEST_CASE("session: integer numeric fields accept exact integral JSON values") {
  auto bytes = encode_session(complete_snapshot());
  REQUIRE(bytes.has_value());
  auto document = parse(*bytes);
  document.as_object()->set("game_time_seconds", json::Value::integer(17));
  document.as_object()->find("settings")->as_object()->set(
      "fov_degrees", json::Value::integer(90));
  const auto loaded = decode_session(json::write(std::move(document)), kIdentity);
  REQUIRE(loaded.has_value());
  CHECK(loaded->game_time_seconds == 17.0);
  CHECK(loaded->settings.fov_degrees == 90.0f);
}

}  // namespace
