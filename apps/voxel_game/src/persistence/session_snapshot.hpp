// T3.6: complete, immutable owner-to-disk session state and its versioned JSON
// codec. Parsing, migration and serialization run on the save service's worker.
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include <ws/core/result.hpp>
#include <ws/physics/3d/character_controller.hpp>
#include <ws/settings/json.hpp>

#include "inventory.hpp"
#include "persistence/saved_chunk_source.hpp"
#include "settings.hpp"

namespace voxel::persistence {

inline constexpr std::int64_t kSessionDocumentVersion = 2;

struct SessionSnapshot {
  WorldIdentity identity{};
  std::string world_name{"World"};
  std::int64_t created_unix_seconds = 0;
  double game_time_seconds = 0.0;
  std::optional<ws::physics3d::CharacterPose> player;
  std::array<ItemStack, kInventorySize> inventory{};
  int hotbar_slot = 0;
  Settings settings{};

  // The migrated source document. Known fields are replaced on encode; unknown
  // root and nested fields survive. New/missing files start with an empty root.
  ws::settings::json::Object retained{};
};

[[nodiscard]] SessionSnapshot default_session_snapshot(WorldIdentity identity);

// Identity mismatches, malformed schemas, unsupported versions and invalid
// inventory/settings/metadata are hard errors. A structurally valid but unsafe
// look/pose value produces no saved pose, allowing the owner to use safe spawn.
[[nodiscard]] ws::core::Result<SessionSnapshot> decode_session(
    std::string_view bytes, WorldIdentity expected_identity);
[[nodiscard]] ws::core::Result<std::string> encode_session(
    const SessionSnapshot& snapshot);

}  // namespace voxel::persistence
