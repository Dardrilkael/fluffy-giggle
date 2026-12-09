#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>

#include "world.hpp"

// Compiled production content. Phase 7 will load and validate the same rules
// from source data; generation workers only see these compact ID-indexed rows.
namespace voxel::production_content {

enum class OreShape : std::uint8_t { pocket, vein };

struct OreRule {
  Block ore = Block::coal_ore;
  Block host = Block::stone;
  int minimum_y = 0;
  int maximum_y = 0;
  // The high-tail width of the rule's deterministic 3D field.
  float scarcity = 0.0f;
  float horizontal_scale = 0.0f;
  float vertical_scale = 0.0f;
  OreShape shape = OreShape::pocket;
  std::uint32_t seed_offset = 0;
};

inline constexpr std::array<OreRule, 2> kOreRules{{
    {Block::coal_ore, Block::stone, 4, 48, 0.24f, 0.19f, 0.24f,
     OreShape::pocket, 0x51ED270Bu},
    {Block::iron_ore, Block::stone, 3, 30, 0.18f, 0.12f, 0.17f,
     OreShape::vein, 0x1A2B3C4Du},
}};

enum class DecorationKind : std::uint8_t { tree, ruin, village };
enum class DecorationPlacement : std::uint8_t { region_column };

struct DecorationRule {
  DecorationKind kind = DecorationKind::tree;
  DecorationPlacement placement = DecorationPlacement::region_column;
  int region_size = 1;
  float density = 0.0f;
  int horizontal_radius = 0;
  int support_radius = 0;
  int vertical_radius = 0;
  int minimum_surface_y = 0;
  int maximum_surface_y = 0;
  std::uint32_t biome_mask = 0;
  std::array<Block, 8> support_blocks{};
  std::size_t support_count = 0;
  std::uint32_t seed_offset = 0;

  [[nodiscard]] constexpr int required_halo() const noexcept {
    // An anchor one horizontal radius outside the result chunk can still
    // write into it, and that anchor's support footprint extends farther.
    return horizontal_radius + support_radius;
  }

  [[nodiscard]] constexpr bool supports(Biome biome) const noexcept {
    const auto index = static_cast<std::uint32_t>(biome);
    return index < 32u && (biome_mask & (1u << index)) != 0u;
  }

  [[nodiscard]] constexpr bool supports(Block block) const noexcept {
    for (std::size_t i = 0; i < support_count; ++i) {
      if (support_blocks[i] == block) return true;
    }
    return false;
  }
};

constexpr std::uint32_t biome_mask(
    std::initializer_list<Biome> biomes) noexcept {
  std::uint32_t result = 0;
  for (const Biome biome : biomes) {
    result |= 1u << static_cast<std::uint32_t>(biome);
  }
  return result;
}

inline constexpr std::uint32_t kTreeBiomes = biome_mask({
    Biome::plains, Biome::forest, Biome::tropical_rainforest,
    Biome::tropical_seasonal_forest, Biome::temperate_deciduous_forest,
    Biome::boreal_forest, Biome::savanna, Biome::mediterranean_woodland,
    Biome::temperate_rainforest, Biome::mangrove,
});
inline constexpr std::uint32_t kRuinBiomes = biome_mask({
    Biome::plains, Biome::forest, Biome::desert, Biome::mountain,
    Biome::temperate_deciduous_forest, Biome::temperate_grassland,
    Biome::hot_desert, Biome::boreal_forest, Biome::savanna,
    Biome::alpine_meadow, Biome::mediterranean_woodland, Biome::shrubland,
    Biome::cold_steppe, Biome::badlands, Biome::rocky_plateau,
});

inline constexpr std::array<DecorationRule, 3> kDecorationRules{{
    {DecorationKind::tree, DecorationPlacement::region_column,
     8, 0.58f, 2, 1, 5, 13, 52, kTreeBiomes,
     {Block::grass, Block::dirt, Block::mossy_stone, Block::mud,
      Block::peat},
     5, 0x1F1F1F1Fu},
    {DecorationKind::ruin, DecorationPlacement::region_column,
     40, 0.34f, 4, 1, 5, 13, 50, kRuinBiomes,
     {Block::grass, Block::dirt, Block::stone, Block::sand,
      Block::mossy_stone, Block::sandstone, Block::red_sand,
      Block::basalt},
     8, 0xBADC0DEu},
    {DecorationKind::village, DecorationPlacement::region_column,
     80, 0.45f, 6, 1, 7, 13, 44, kRuinBiomes,
     {Block::grass, Block::dirt, Block::mossy_stone},
     3, 0x71A6E123u},
}};

[[nodiscard]] consteval int derive_feature_halo() {
  int result = 1;  // surface slope also needs one column on every side
  for (const DecorationRule& rule : kDecorationRules) {
    if (rule.required_halo() > result) result = rule.required_halo();
  }
  return result;
}

inline constexpr int kFeatureHalo = derive_feature_halo();

static_assert(kFeatureHalo == 7);
static_assert(kOreRules[0].minimum_y <= kOreRules[0].maximum_y);
static_assert(kDecorationRules[0].support_count <=
              kDecorationRules[0].support_blocks.size());

}  // namespace voxel::production_content
