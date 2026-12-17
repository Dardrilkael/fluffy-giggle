#pragma once

#include <cstdint>

#include <ws/rgba_terrain_core/rgba_terrain.hpp>
#include <ws/rgba_terrain_core/world_plan.hpp>

#include "chunk_layout.hpp"

// Shared configuration for the authoritative voxel-game terrain pipeline.
// Feature scales are absolute game-space units (one block = one unit), not
// ratios recomputed from requested PNG dimensions.
//
// Persistence stores the generator version and seed, not a serialized
// WorldPlan. Treat each generator-version profile as immutable: changing any
// scale, hydrology setting, default biome/ecosystem definition, terrain pass,
// or authored coast/shelf requires a new generator version and a retained
// factory for older saves. Never silently change the meaning of v2 or v3.
namespace voxel::terrain_world_profile {

inline constexpr float kMinimumHeight = 0.0f;
inline constexpr float kMaximumHeight = 56.0f;
inline constexpr std::uint32_t kVolumeHeight =
    static_cast<std::uint32_t>(kWorldHeight);
inline constexpr std::uint32_t kSeaLevel = 12;

// Legacy v2 finite plan, centered on signed game coordinate zero. New v3
// worlds instantiate plans of this size independently for each island.
inline constexpr std::int64_t kProductionWidth = 4096;
inline constexpr std::int64_t kProductionDepth = 4096;
inline constexpr std::int64_t kProductionOriginX = -kProductionWidth / 2;
inline constexpr std::int64_t kProductionOriginZ = -kProductionDepth / 2;
inline constexpr std::int64_t kPreviewOriginX =
    (kProductionWidth - 256) / 2;
inline constexpr std::int64_t kPreviewOriginZ =
    (kProductionDepth - 256) / 2;
// RGBA map sidecars describe the finite v2 sampler export and stay at v2.
// Generator versions on saved voxel chunks are a separate contract: v2 keeps
// the finite 4096² world; v3 selects deterministic global archipelago islands.
inline constexpr std::uint32_t kTerrainMapGeneratorVersion = 2;
inline constexpr std::uint32_t kLegacyGeneratorVersion = 2;
inline constexpr std::uint32_t kArchipelagoGeneratorVersion = 3;
inline constexpr std::uint32_t kGeneratorVersion = kArchipelagoGeneratorVersion;
inline constexpr std::uint32_t kContentVersion = 1;
inline constexpr const char* kGeneratorIdentity =
    "ws.voxel.world-sampler";

inline constexpr double kContinentScale = 133.12;
inline constexpr double kProvinceScale = 58.88;
inline constexpr double kEcosystemScale = 30.72;
inline constexpr double kSubBiomeScale = 11.52;
inline constexpr double kHabitatScale = 3.84;
inline constexpr double kRoutingCellScale = 8.0;

[[nodiscard]] inline ws::rgba_terrain_core::WorldPlan make_world_plan(
    std::int64_t width, std::int64_t depth, std::uint64_t seed) {
    auto plan = ws::rgba_terrain_core::make_default_world_plan(
        width, depth, seed);
    plan.scales.continent_scale = kContinentScale;
    plan.scales.province_scale = kProvinceScale;
    plan.scales.ecosystem_scale = kEcosystemScale;
    plan.scales.sub_biome_scale = kSubBiomeScale;
    plan.scales.habitat_scale = kHabitatScale;
    plan.hydrology.routing_cell_scale = kRoutingCellScale;
    plan.validate();
    return plan;
}

[[nodiscard]] inline ws::rgba_terrain_core::WorldPlan make_production_plan(
    std::uint64_t seed) {
    return make_world_plan(kProductionWidth, kProductionDepth, seed);
}

// The only signed-game -> finite-plan translation used by production terrain.
[[nodiscard]] inline constexpr std::int64_t plan_x(std::int64_t game_x) {
    return game_x - kProductionOriginX;
}

[[nodiscard]] inline constexpr std::int64_t plan_z(std::int64_t game_z) {
    return game_z - kProductionOriginZ;
}

[[nodiscard]] inline ws::rgba_terrain_core::TerrainSettings settings() {
    ws::rgba_terrain_core::TerrainSettings result;
    result.min_height = kMinimumHeight;
    result.max_height = kMaximumHeight;
    result.volume_height = kVolumeHeight;
    result.sea_level = kSeaLevel;
    result.subsurface_depth = 4;
    return result;
}

[[nodiscard]] inline ws::rgba_terrain_core::ChannelLayout layout() {
    ws::rgba_terrain_core::ChannelLayout result;
    result.channels = {
        ws::rgba_terrain_core::ChannelRole::Height16Msb,
        ws::rgba_terrain_core::ChannelRole::Height16Lsb,
        ws::rgba_terrain_core::ChannelRole::MaterialFeatureFlags,
        ws::rgba_terrain_core::ChannelRole::BiomeId,
    };
    return result;
}

}  // namespace voxel::terrain_world_profile
