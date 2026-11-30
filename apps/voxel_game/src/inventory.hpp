// The voxel game's item vocabulary and starter recipes.
// Stack storage and transactional crafting live in reusable ws::gameplay.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include <ws/gameplay/inventory.hpp>

namespace voxel {

enum class Item : std::uint8_t {
  grass, dirt, stone, wood, sand, cobblestone, planks, sticks,
  bricks, glass, leaves, coal, iron_ore, iron_ingot,
  // The tool items are CONTIGUOUS and ordered like tool_defs.hpp's Tool
  // enum (hand excluded) - tool_of()/item_of() are arithmetic on that.
  wooden_pickaxe, stone_pickaxe, iron_pickaxe,
  wooden_axe, stone_axe, iron_axe,
  wooden_shovel, stone_shovel, iron_shovel,
  count
};

inline constexpr std::size_t kItemCount =
    static_cast<std::size_t>(Item::count);
inline constexpr std::size_t kHotbarSize = 9;
inline constexpr std::size_t kInventorySize = 27;
inline constexpr std::uint16_t kMaxStack = 64;

using ItemStack = ws::gameplay::ItemStack<Item>;
using Inventory =
    ws::gameplay::Inventory<Item, kInventorySize, kMaxStack>;
using Ingredient = ws::gameplay::Ingredient<Item>;
using Recipe = ws::gameplay::Recipe<Item, 4>;

// The recipe book is SHAPELESS: a tool's cost is material + sticks, with the
// head size standing in for the shaped grid (pickaxe 3, axe 2, shovel 1).
// Tool outputs craft through craft_unstackable (tool_defs.hpp's
// craft_recipe), so each tool lands unworn in its own slot.
inline constexpr std::array<Recipe, 15> kRecipes{{
    Recipe{{Ingredient{Item::wood, 1}, {}, {}, {}}, 1, Item::planks, 4},
    Recipe{{Ingredient{Item::planks, 2}, {}, {}, {}}, 1, Item::sticks, 4},
    Recipe{{Ingredient{Item::stone, 4}, {}, {}, {}}, 1, Item::cobblestone, 4},
    Recipe{{Ingredient{Item::cobblestone, 4}, {}, {}, {}}, 1, Item::bricks, 1},
    Recipe{{Ingredient{Item::sand, 4}, {}, {}, {}}, 1, Item::glass, 1},
    Recipe{{Ingredient{Item::coal, 1}, Ingredient{Item::iron_ore, 1}, {}, {}},
           2, Item::iron_ingot, 1},
    Recipe{{Ingredient{Item::planks, 3}, Ingredient{Item::sticks, 2}, {}, {}},
           2, Item::wooden_pickaxe, 1},
    Recipe{{Ingredient{Item::cobblestone, 3}, Ingredient{Item::sticks, 2}, {}, {}},
           2, Item::stone_pickaxe, 1},
    Recipe{{Ingredient{Item::iron_ingot, 3}, Ingredient{Item::sticks, 2}, {}, {}},
           2, Item::iron_pickaxe, 1},
    Recipe{{Ingredient{Item::planks, 2}, Ingredient{Item::sticks, 2}, {}, {}},
           2, Item::wooden_axe, 1},
    Recipe{{Ingredient{Item::cobblestone, 2}, Ingredient{Item::sticks, 2}, {}, {}},
           2, Item::stone_axe, 1},
    Recipe{{Ingredient{Item::iron_ingot, 2}, Ingredient{Item::sticks, 2}, {}, {}},
           2, Item::iron_axe, 1},
    Recipe{{Ingredient{Item::planks, 1}, Ingredient{Item::sticks, 2}, {}, {}},
           2, Item::wooden_shovel, 1},
    Recipe{{Ingredient{Item::cobblestone, 1}, Ingredient{Item::sticks, 2}, {}, {}},
           2, Item::stone_shovel, 1},
    Recipe{{Ingredient{Item::iron_ingot, 1}, Ingredient{Item::sticks, 2}, {}, {}},
           2, Item::iron_shovel, 1},
}};

using ws::gameplay::can_craft;
using ws::gameplay::craft;
using ws::gameplay::craft_unstackable;
using ws::gameplay::damage_tool;
using ws::gameplay::remaining_durability;

}  // namespace voxel
