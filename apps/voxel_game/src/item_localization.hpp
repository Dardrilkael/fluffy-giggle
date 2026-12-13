// Localized presentation names for gameplay items. Kept separate from the
// generic string-table helpers so headless services need no gameplay includes.
#pragma once

#include "inventory.hpp"
#include "localization.hpp"

namespace voxel::text {

[[nodiscard]] inline const char* item_name(Item item) noexcept {
  using Id = strings::Id;
  constexpr std::array<Id, kItemCount> names{{
      Id::item_grass, Id::item_dirt, Id::item_stone, Id::item_wood,
      Id::item_sand, Id::item_cobblestone, Id::item_planks, Id::item_sticks,
      Id::item_bricks, Id::item_glass, Id::item_leaves, Id::item_coal,
      Id::item_iron_ore, Id::item_iron_ingot, Id::tool_wooden_pickaxe,
      Id::tool_stone_pickaxe, Id::tool_iron_pickaxe, Id::tool_wooden_axe,
      Id::tool_stone_axe, Id::tool_iron_axe, Id::tool_wooden_shovel,
      Id::tool_stone_shovel, Id::tool_iron_shovel}};
  const auto index = static_cast<std::size_t>(item);
  return text::get(index < names.size() ? names[index] : Id::item_unknown);
}

}  // namespace voxel::text
