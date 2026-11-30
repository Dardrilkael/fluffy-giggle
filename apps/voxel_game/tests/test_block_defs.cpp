// apps/voxel_game - test_block_defs.cpp: the Phase B content-table suite.
// Verifies that every Block row is coherent (mineable ⇔ hardness ≥ 0,
// drop maps to a valid item, occlusion/render_class agree) and that the
// tool table tiers are ordered wood < stone < iron. No GPU needed.

#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <cstdint>

#include "block_defs.hpp"
#include "tool_defs.hpp"
#include "inventory.hpp"
#include "world.hpp"

using namespace voxel;

TEST_CASE("block defs: every row is coherent") {
  for (std::size_t i = 0; i < kBlockCount; ++i) {
    const auto block = static_cast<Block>(i);
    const auto& def = block_def(block);
    CAPTURE(i);

    // Mineable ⇔ hardness ≥ 0.
    const auto dig = dig_target(block);
    const auto hand_result = ws::gameplay::get_dig_result(
        dig, ws::gameplay::kHand);
    CHECK(hand_result.mineable == (def.hardness >= 0.0f));

    // Air and water are never mineable.
    if (block == Block::air || block == Block::water) {
      CHECK(def.hardness < 0.0f);
      CHECK_FALSE(hand_result.mineable);
      CHECK(def.drop_count == 0);
    }

    // Every mineable block drops a valid item.
    if (def.hardness >= 0.0f && def.drop_count > 0) {
      CHECK(static_cast<std::size_t>(def.drop) < kItemCount);
    }

    // Solid + occludes consistency: cut-out blocks are solid but never occlude.
    if (def.render_class == RenderClass::cutout) {
      CHECK(def.solid);
      CHECK_FALSE(def.occludes);
    }

    // Liquid blocks are not solid.
    if (def.render_class == RenderClass::liquid) {
      CHECK_FALSE(def.solid);
    }

    // tint_of agrees with the table.
    CHECK(tint_of(block) == def.tint);
    CHECK(is_solid(block) == def.solid);
  }
}

TEST_CASE("block defs: occlusion matches pre-table behaviour") {
  // Leaves, glass, ice are solid but do not occlude.
  CHECK(block_def(Block::leaves).solid);
  CHECK_FALSE(block_def(Block::leaves).occludes);
  CHECK(block_def(Block::glass).solid);
  CHECK_FALSE(block_def(Block::glass).occludes);
  CHECK(block_def(Block::ice).solid);
  CHECK_FALSE(block_def(Block::ice).occludes);

  // Stone occludes.
  CHECK(block_def(Block::stone).solid);
  CHECK(block_def(Block::stone).occludes);
}

TEST_CASE("block defs: drop items are correct for the original vocabulary") {
  CHECK(block_def(Block::stone).drop == Item::cobblestone);
  CHECK(block_def(Block::grass).drop == Item::grass);
  CHECK(block_def(Block::dirt).drop == Item::dirt);
  CHECK(block_def(Block::wood).drop == Item::wood);
  CHECK(block_def(Block::coal_ore).drop == Item::coal);
  CHECK(block_def(Block::iron_ore).drop == Item::iron_ore);
}

TEST_CASE("tool defs: tiers are ordered wood < stone < iron") {
  for (std::size_t group = 0; group < 3; ++group) {
    const auto base = 1 + group * 3;  // wooden, stone, iron within each group
    const auto wood = kToolDefs[base];
    const auto stone = kToolDefs[base + 1];
    const auto iron = kToolDefs[base + 2];

    CHECK(wood.group == stone.group);
    CHECK(stone.group == iron.group);
    CHECK(wood.speed < stone.speed);
    CHECK(stone.speed < iron.speed);
    CHECK(wood.level < stone.level);
    CHECK(stone.level < iron.level);
    CHECK(wood.max_wear < stone.max_wear);
    CHECK(stone.max_wear < iron.max_wear);
  }
}

TEST_CASE("tool defs: tool_of / item_of round trip") {
  for (std::size_t i = 1; i < kToolCount; ++i) {
    const auto tool = static_cast<Tool>(i);
    const auto item = item_of(tool);
    CAPTURE(i);
    CHECK(tool_of(item) == tool);
    CHECK(is_tool_item(item));
  }
  // Hand is the fallback for non-tool items.
  CHECK(tool_of(Item::grass) == Tool::hand);
  CHECK(tool_of(Item::dirt) == Tool::hand);
  CHECK(tool_of(Item::count) == Tool::hand);
}

TEST_CASE("tool defs: capability_of matches the table") {
  CHECK(capability_of(Item::wooden_pickaxe).group == ToolGroup::pickaxe);
  CHECK(capability_of(Item::wooden_pickaxe).level == 1);
  CHECK(capability_of(Item::wooden_pickaxe).speed == 2.0f);
  CHECK(capability_of(Item::iron_shovel).group == ToolGroup::shovel);
  CHECK(capability_of(Item::iron_shovel).level == 3);
  CHECK(capability_of(Item::grass).group == ToolGroup::hand);
  CHECK(capability_of(Item::grass).max_wear == 0);
}

TEST_CASE("tool defs: recipes produce tools via craft_recipe") {
  Inventory inv;
  // Give enough planks and sticks for a wooden pickaxe (3 planks + 2 sticks).
  (void)inv.add(Item::planks, 3);
  (void)inv.add(Item::sticks, 2);
  const auto& recipe = kRecipes[6];  // wooden_pickaxe
  CHECK(recipe.output == Item::wooden_pickaxe);
  CHECK(recipe_ready(inv, recipe));
  CHECK(craft_recipe(inv, recipe));
  // The tool should be in some slot, unworn, count 1.
  bool found = false;
  for (std::size_t i = 0; i < kInventorySize; ++i) {
    if (inv.slot(i).item == Item::wooden_pickaxe && !inv.slot(i).empty()) {
      CHECK(inv.slot(i).count == 1);
      CHECK(inv.slot(i).wear == 0);
      found = true;
    }
  }
  CHECK(found);
}

TEST_CASE("tool defs: recipe_ready accounts for a free output slot") {
  Inventory inv;
  // Slot 0: 3 planks (will be consumed, freeing the slot for the tool).
  // All other slots: full stacks of sticks (no empty slot anywhere).
  inv.mutable_slot(0) = {Item::planks, 3, 0};
  for (std::size_t i = 1; i < kInventorySize; ++i) {
    (void)inv.add(Item::sticks, kMaxStack);
  }
  // After consuming 3 planks + 2 sticks, slot 0 becomes empty -> tool fits.
  const auto& recipe = kRecipes[6];  // wooden_pickaxe (3 planks + 2 sticks)
  CHECK(recipe_ready(inv, recipe));
  CHECK(craft_recipe(inv, recipe));
  // The tool should be in slot 0 (the freed slot).
  CHECK(inv.slot(0).item == Item::wooden_pickaxe);
  CHECK(inv.slot(0).count == 1);
  CHECK(inv.slot(0).wear == 0);
}

TEST_CASE("dig: stone needs a pickaxe, dirt does not") {
  const auto stone_dig = dig_target(Block::stone);
  const auto dirt_dig = dig_target(Block::dirt);

  // Hand on stone: mineable but no harvest.
  const auto hand_stone = ws::gameplay::get_dig_result(
      stone_dig, ws::gameplay::kHand);
  CHECK(hand_stone.mineable);
  CHECK_FALSE(hand_stone.can_harvest);

  // Wooden pickaxe on stone: mineable and harvestable.
  const auto& wood_pick = capability_of(Item::wooden_pickaxe);
  const auto pick_stone = ws::gameplay::get_dig_result(stone_dig, wood_pick);
  CHECK(pick_stone.mineable);
  CHECK(pick_stone.can_harvest);
  CHECK(pick_stone.dig_seconds < hand_stone.dig_seconds);

  // Hand on dirt: mineable and harvestable.
  const auto hand_dirt = ws::gameplay::get_dig_result(
      dirt_dig, ws::gameplay::kHand);
  CHECK(hand_dirt.mineable);
  CHECK(hand_dirt.can_harvest);

  // Shovel on dirt: faster than hand.
  const auto& wood_shovel = capability_of(Item::wooden_shovel);
  const auto shovel_dirt = ws::gameplay::get_dig_result(dirt_dig, wood_shovel);
  CHECK(shovel_dirt.dig_seconds < hand_dirt.dig_seconds);
}

TEST_CASE("dig: iron ore needs stone tier or better") {
  const auto iron_dig = dig_target(Block::iron_ore);

  const auto hand_result = ws::gameplay::get_dig_result(
      iron_dig, ws::gameplay::kHand);
  CHECK(hand_result.mineable);
  CHECK_FALSE(hand_result.can_harvest);

  const auto& wood_pick = capability_of(Item::wooden_pickaxe);
  const auto wood_result = ws::gameplay::get_dig_result(iron_dig, wood_pick);
  CHECK(wood_result.mineable);
  CHECK_FALSE(wood_result.can_harvest);  // level 1 < required 2

  const auto& stone_pick = capability_of(Item::stone_pickaxe);
  const auto stone_result = ws::gameplay::get_dig_result(iron_dig, stone_pick);
  CHECK(stone_result.mineable);
  CHECK(stone_result.can_harvest);  // level 2 >= required 2

  const auto& iron_pick = capability_of(Item::iron_pickaxe);
  const auto iron_result = ws::gameplay::get_dig_result(iron_dig, iron_pick);
  CHECK(iron_result.can_harvest);
  CHECK(iron_result.dig_seconds < stone_result.dig_seconds);
}
