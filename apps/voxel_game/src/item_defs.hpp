// apps/voxel_game - item_defs.hpp: the item vocabulary's presentation
// and placement rules.
//
// Engine-free helpers over the Item enum shared by the HUD (names,
// icon tiles, tints) and the gameplay session (which blocks an item may
// place). Extracted from main.cpp's anonymous namespace (T1.2) so the
// session and the HUD cannot drift apart; the tables stay the app's own
// content, never a ws library's.
#pragma once

#include "block_defs.hpp"
#include "hotbar.hpp"
#include "inventory.hpp"
#include "texture_atlas.hpp"
#include "tool_defs.hpp"

namespace voxel::items {

// The short display name (hard-coded English for now; the string-table
// work is plan Phase 7).
[[nodiscard]] inline const char* name(Item item) {
  if (is_tool_item(item)) return tool_name(tool_of(item));
  constexpr const char* names[] = {"grass","dirt","stone","wood","sand",
    "cobble","planks","sticks","bricks","glass","leaves","coal","iron ore","iron"};
  const auto index = static_cast<std::size_t>(item);
  return index < sizeof(names) / sizeof(names[0]) ? names[index] : "item";
}

// The icon tint for items that have no matching world texture (sticks,
// ingots, tools by tier). RGBA packed for r2d::rgba-compatible use.
[[nodiscard]] inline std::uint32_t tint(Item item) {
  switch (item) {
    case Item::grass: return tint_of(Block::grass);
    case Item::dirt: return tint_of(Block::dirt);
    case Item::stone: return tint_of(Block::stone);
    case Item::wood: return tint_of(Block::wood);
    case Item::sand: return tint_of(Block::sand);
    case Item::cobblestone: return tint_of(Block::cobblestone);
    case Item::planks: return tint_of(Block::planks);
    case Item::bricks: return tint_of(Block::bricks);
    case Item::glass: return tint_of(Block::glass);
    case Item::leaves: return tint_of(Block::leaves);
    case Item::coal: return tint_of(Block::coal_ore);
    case Item::iron_ore: return tint_of(Block::iron_ore);
    case Item::sticks: return 0xB48C5AFFu;   // warm wood tone
    case Item::iron_ingot: return 0xCDD2DCu; // cool metal
    default: break;
  }
  // Tools: tint by tier so the hotbar reads wood/stone/iron at a glance.
  if (is_tool_item(item)) {
    switch (capability_of(item).level) {
      case 1: return 0xA47E53u;  // wood
      case 2: return 0x96969Bu;  // stone
      case 3: return 0xCDD2DCu;  // iron
      default: break;
    }
  }
  return 0xFFFFFFFFu;
}

// Which world block an item may place (the placement rule's allowlist).
// Tools never place. false = not a placeable block.
[[nodiscard]] inline bool to_block(Item item, Block& block) {
  switch (item) {
    case Item::grass: block=Block::grass; return true;
    case Item::dirt: block=Block::dirt; return true;
    case Item::stone: block=Block::stone; return true;
    case Item::wood: block=Block::wood; return true;
    case Item::sand: block=Block::sand; return true;
    case Item::cobblestone: block=Block::cobblestone; return true;
    case Item::planks: block=Block::planks; return true;
    case Item::bricks: block=Block::bricks; return true;
    case Item::glass: block=Block::glass; return true;
    case Item::leaves: block=Block::leaves; return true;
    default: return false;
  }
}

// The atlas tile an item's icon uses - derived from the same (block,
// face) table the mesher reads, so the icon can never drift from the
// world geometry's look. -1 for crafted materials with no block
// texture (sticks, ingots, tools).
[[nodiscard]] inline int icon_tile(Item item) {
  Block block{};
  if (!to_block(item, block)) return -1;
  return atlas::kTileFor[static_cast<std::size_t>(block)][0];
}

}  // namespace voxel::items
