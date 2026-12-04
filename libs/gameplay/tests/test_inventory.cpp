#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <type_traits>

#include <ws/gameplay/inventory.hpp>

namespace {
enum class Item : unsigned char { wood, planks, sticks, stone, count };
using Inventory = ws::gameplay::Inventory<Item, 3, 8>;
using Recipe = ws::gameplay::Recipe<Item, 4>;

static_assert(std::is_trivially_copyable_v<Inventory>);
static_assert(std::is_standard_layout_v<Inventory>);
}  // namespace

TEST_CASE("inventory: merge before empty slots and report accepted amount") {
  Inventory inventory;
  CHECK(inventory.add(Item::wood, 6) == 6);
  CHECK(inventory.add(Item::wood, 5) == 5);
  CHECK(inventory.slot(0).count == 8);
  CHECK(inventory.slot(1).count == 3);
  CHECK(inventory.count(Item::wood) == 11);
  CHECK(inventory.add(Item::stone, 30) == 8);
  CHECK(inventory.count(Item::stone) == 8);
}

TEST_CASE("inventory: removal is all-or-nothing and clears empty stacks") {
  Inventory inventory;
  REQUIRE(inventory.add(Item::wood, 10) == 10);
  CHECK_FALSE(inventory.remove(Item::wood, 11));
  CHECK(inventory.count(Item::wood) == 10);
  CHECK(inventory.remove(Item::wood, 8));
  CHECK(inventory.slot(0).empty());
  CHECK(inventory.slot(1).count == 2);
}

TEST_CASE("inventory: selected-slot removal is bounded and all-or-nothing") {
  Inventory inventory;
  REQUIRE(inventory.add(Item::wood, 8) == 8);
  REQUIRE(inventory.add(Item::stone, 3) == 3);
  REQUIRE(inventory.add(Item::wood, 8) == 8);
  CHECK(inventory.slot(0).item == Item::wood);
  CHECK(inventory.slot(0).count == 8);
  CHECK(inventory.slot(2).item == Item::wood);
  CHECK(inventory.slot(2).count == 8);
  CHECK_FALSE(inventory.remove_from_slot(2, 9));
  CHECK(inventory.slot(2).count == 8);
  CHECK(inventory.remove_from_slot(2, 1));
  CHECK(inventory.slot(2).count == 7);
  CHECK(inventory.slot(0).count == 8);
  CHECK_FALSE(inventory.remove_from_slot(3, 1));
  CHECK_FALSE(inventory.remove_from_slot(99, 1));
  CHECK(inventory.remove_from_slot(2, 7));
  CHECK(inventory.slot(2).empty());
}
TEST_CASE("inventory: slot swapping is bounded and value-semantic") {
  Inventory inventory;
  REQUIRE(inventory.add(Item::wood, 5) == 5);
  REQUIRE(inventory.add(Item::stone, 2) == 2);
  inventory.swap_slots(0, 1);
  CHECK(inventory.slot(0).item == Item::stone);
  CHECK(inventory.slot(0).count == 2);
  CHECK(inventory.slot(1).item == Item::wood);
  CHECK(inventory.slot(1).count == 5);
  inventory.swap_slots(0, 99);
  CHECK(inventory.slot(0).item == Item::stone);
}

TEST_CASE("inventory: worn stacks never merge with unworn ones") {
  Inventory inventory;
  REQUIRE(inventory.add_unstackable(Item::stone));
  auto& held = inventory.mutable_slot(0);
  CHECK(held.count == 1);
  CHECK(held.wear == 0);

  // Damage the held tool, then add an identical fresh item: it must land in
  // a new slot rather than erase the wear record.
  CHECK_FALSE(ws::gameplay::damage_tool(held, 10, 3));
  CHECK(held.wear == 3);
  CHECK(ws::gameplay::remaining_durability(held, 10) == 7);
  CHECK(inventory.add(Item::stone, 1) == 1);
  CHECK(inventory.slot(0).count == 1);
  CHECK(inventory.slot(0).wear == 3);
  CHECK(inventory.slot(1).count == 1);
  CHECK(inventory.slot(1).wear == 0);

  CHECK(ws::gameplay::remaining_durability(held, 10) == 7);
  CHECK(ws::gameplay::remaining_durability(held, 0) == 0);
  // Slot swapping carries the wear with the tool.
  inventory.swap_slots(0, 1);
  CHECK(inventory.slot(0).wear == 0);
  CHECK(inventory.slot(1).wear == 3);
}

TEST_CASE("inventory: unstackable items take one empty slot each") {
  Inventory inventory;
  CHECK(inventory.add_unstackable(Item::stone));
  CHECK(inventory.add_unstackable(Item::stone));
  CHECK(inventory.slot(0).count == 1);
  CHECK(inventory.slot(1).count == 1);
  REQUIRE(inventory.add(Item::wood, 8) == 8);
  CHECK_FALSE(inventory.add_unstackable(Item::stone));  // full: all 3 slots
  CHECK(inventory.count(Item::stone) == 2);
}

TEST_CASE("inventory: a tool breaks exactly at max wear and clears the slot") {
  Inventory inventory;
  REQUIRE(inventory.add_unstackable(Item::stone));
  auto& held = inventory.mutable_slot(0);
  for (int i = 0; i < 4; ++i) {
    CHECK_FALSE(ws::gameplay::damage_tool(held, 5));
  }
  CHECK(held.wear == 4);
  CHECK(held.count == 1);
  CHECK(ws::gameplay::remaining_durability(held, 5) == 1);
  CHECK(ws::gameplay::damage_tool(held, 5));  // the fifth use breaks it
  CHECK(inventory.slot(0).empty());
  CHECK(inventory.slot(0).wear == 0);
  CHECK_FALSE(ws::gameplay::damage_tool(held, 5));  // empty slot: no-op

  // The bare hand (max_wear 0) never breaks.
  CHECK_FALSE(ws::gameplay::damage_tool(held, 0, 999));

  // One big hit can also break a fresh tool.
  REQUIRE(inventory.add_unstackable(Item::stone));
  CHECK(ws::gameplay::damage_tool(inventory.mutable_slot(0), 5, 99));
  CHECK(inventory.slot(0).empty());
}

TEST_CASE("crafting: a tool output occupies its own slot, transactionally") {
  Inventory inventory;
  const Recipe recipe{{
      ws::gameplay::Ingredient<Item>{Item::wood, 2},
      ws::gameplay::Ingredient<Item>{Item::sticks, 1},
      {}, {}}, 2, Item::stone, 1};
  CHECK_FALSE(ws::gameplay::craft_unstackable(inventory, recipe));
  REQUIRE(inventory.add(Item::wood, 2) == 2);
  REQUIRE(inventory.add(Item::sticks, 1) == 1);
  CHECK(ws::gameplay::craft_unstackable(inventory, recipe));
  CHECK(inventory.count(Item::wood) == 0);
  CHECK(inventory.count(Item::sticks) == 0);
  CHECK(inventory.slot(0).item == Item::stone);
  CHECK(inventory.slot(0).count == 1);
  CHECK(inventory.slot(0).wear == 0);

  // Full inventory whose ingredient stacks SURVIVE the removal: no slot
  // opens for the tool, so the craft must fail without eating anything.
  REQUIRE(inventory.add(Item::wood, 8) == 8);
  REQUIRE(inventory.add(Item::sticks, 8) == 8);
  CHECK(inventory.slot(1).count == 8);
  CHECK(inventory.slot(2).count == 8);
  CHECK_FALSE(ws::gameplay::craft_unstackable(inventory, recipe));
  CHECK(inventory.count(Item::wood) == 8);
  CHECK(inventory.count(Item::sticks) == 8);
  CHECK(inventory.count(Item::stone) == 1);

  // Multi-output recipes stay on the stackable path.
  Recipe two = recipe;
  two.output_count = 2;
  CHECK_FALSE(ws::gameplay::craft_unstackable(inventory, two));
}

TEST_CASE("crafting: repeated ingredients are accumulated before consuming") {
  Inventory inventory;
  REQUIRE(inventory.add(Item::wood, 3) == 3);
  const Recipe recipe{{
      ws::gameplay::Ingredient<Item>{Item::wood, 2},
      ws::gameplay::Ingredient<Item>{Item::wood, 2},
      {}, {}}, 2, Item::planks, 4};
  CHECK_FALSE(ws::gameplay::can_craft(inventory, recipe));
  CHECK_FALSE(ws::gameplay::craft(inventory, recipe));
  CHECK(inventory.count(Item::wood) == 3);
  REQUIRE(inventory.add(Item::wood, 1) == 1);
  CHECK(ws::gameplay::craft(inventory, recipe));
  CHECK(inventory.count(Item::wood) == 0);
  CHECK(inventory.count(Item::planks) == 4);
}

TEST_CASE("crafting: output-capacity failure leaves ingredients untouched") {
  Inventory inventory;
  REQUIRE(inventory.add(Item::wood, 8) == 8);
  REQUIRE(inventory.add(Item::stone, 8) == 8);
  REQUIRE(inventory.add(Item::sticks, 8) == 8);
  const Recipe recipe{{
      ws::gameplay::Ingredient<Item>{Item::wood, 1},
      {}, {}, {}}, 1, Item::planks, 1};
  CHECK_FALSE(ws::gameplay::craft(inventory, recipe));
  CHECK(inventory.count(Item::wood) == 8);
  CHECK(inventory.count(Item::planks) == 0);
}
