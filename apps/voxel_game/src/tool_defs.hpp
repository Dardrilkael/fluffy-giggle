// apps/voxel_game - tool_defs.hpp: the tool vocabulary and its capabilities.
//
// One table, indexed by Tool, feeding the same ws::gameplay dig rule for
// every block. Tiers are wood / stone / iron (speed 2 / 4 / 6, mining level
// 1 / 2 / 3, wear 60 / 132 / 251); there is no diamond tier because the
// world has no diamond ore. The bare hand is Tool::hand: speed 1, level 0,
// unbreakable - the fallback whenever the held stack is not a tool.
//
// The Item mapping is arithmetic, not a switch: inventory.hpp keeps the nine
// tool items contiguous in this exact order (hand excluded), and the static
// asserts below pin that invariant.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include <ws/gameplay/tool_capabilities.hpp>

#include "inventory.hpp"

namespace voxel {

enum class Tool : std::uint8_t {
  hand = 0,
  wooden_pickaxe, stone_pickaxe, iron_pickaxe,
  wooden_axe, stone_axe, iron_axe,
  wooden_shovel, stone_shovel, iron_shovel,
  count
};

inline constexpr std::size_t kToolCount = static_cast<std::size_t>(Tool::count);

using ws::gameplay::ToolCapability;
using ws::gameplay::ToolGroup;

inline constexpr std::array<ToolCapability, kToolCount> kToolDefs{{
    ws::gameplay::kHand,                               // hand
    {ToolGroup::pickaxe, 1, 2.0f, 60},                 // wooden_pickaxe
    {ToolGroup::pickaxe, 2, 4.0f, 132},                // stone_pickaxe
    {ToolGroup::pickaxe, 3, 6.0f, 251},                // iron_pickaxe
    {ToolGroup::axe, 1, 2.0f, 60},                     // wooden_axe
    {ToolGroup::axe, 2, 4.0f, 132},                    // stone_axe
    {ToolGroup::axe, 3, 6.0f, 251},                    // iron_axe
    {ToolGroup::shovel, 1, 2.0f, 60},                  // wooden_shovel
    {ToolGroup::shovel, 2, 4.0f, 132},                 // stone_shovel
    {ToolGroup::shovel, 3, 6.0f, 251},                 // iron_shovel
}};

inline constexpr Item kFirstToolItem = Item::wooden_pickaxe;
inline constexpr Item kLastToolItem = Item::iron_shovel;
static_assert(static_cast<std::size_t>(kLastToolItem) -
                      static_cast<std::size_t>(kFirstToolItem) ==
                  kToolCount - 2,
              "the tool items must stay contiguous and Tool-ordered");

[[nodiscard]] constexpr bool is_tool_item(Item item) noexcept {
  return item >= kFirstToolItem && item <= kLastToolItem;
}

// Any non-tool item - including an empty slot's default - is the hand.
[[nodiscard]] constexpr Tool tool_of(Item item) noexcept {
  if (!is_tool_item(item)) return Tool::hand;
  return static_cast<Tool>(static_cast<std::size_t>(item) -
                           static_cast<std::size_t>(kFirstToolItem) + 1);
}

[[nodiscard]] constexpr Item item_of(Tool tool) noexcept {
  if (tool == Tool::hand || tool >= Tool::count) return Item::grass;
  return static_cast<Item>(static_cast<std::size_t>(tool) - 1 +
                           static_cast<std::size_t>(kFirstToolItem));
}

// The capability the held stack digs with. This is the ONLY thing the mining
// loop needs from the item: one array read, no strings, no dispatch.
[[nodiscard]] constexpr const ToolCapability& capability_of(
    Item item) noexcept {
  return kToolDefs[static_cast<std::size_t>(tool_of(item))];
}

[[nodiscard]] constexpr std::uint16_t max_wear_of(Item item) noexcept {
  return capability_of(item).max_wear;
}

[[nodiscard]] constexpr const char* tool_name(Tool tool) noexcept {
  constexpr const char* names[kToolCount] = {
      "hand", "wooden pickaxe", "stone pickaxe", "iron pickaxe",
      "wooden axe", "stone axe", "iron axe",
      "wooden shovel", "stone shovel", "iron shovel"};
  const auto index = static_cast<std::size_t>(tool);
  return names[index < kToolCount ? index : 0];
}

// Crafting dispatch: a tool is one unworn item in its own slot, anything
// else stacks. recipe_ready is the panel's "can I craft this NOW" answer -
// for a tool that includes having a slot for it, so it dry-runs the real
// transaction on a copy (27 slots, no allocation) instead of guessing.
[[nodiscard]] inline bool craft_recipe(Inventory& inventory,
                                       const Recipe& recipe) noexcept {
  if (is_tool_item(recipe.output)) {
    return ws::gameplay::craft_unstackable(inventory, recipe);
  }
  return ws::gameplay::craft(inventory, recipe);
}

[[nodiscard]] inline bool recipe_ready(const Inventory& inventory,
                                       const Recipe& recipe) noexcept {
  if (is_tool_item(recipe.output)) {
    Inventory probe = inventory;
    return ws::gameplay::craft_unstackable(probe, recipe);
  }
  return ws::gameplay::can_craft(inventory, recipe);
}

}  // namespace voxel
