// apps/voxel_game - test_mining.cpp: the Phase C mining-loop suite.
// Exercises the full dig pipeline against a real World: session + defs
// + tool capabilities + inventory, no GPU needed.

#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <cstdint>

#include <ws/gameplay/tool_capabilities.hpp>

#include "block_defs.hpp"
#include "tool_defs.hpp"
#include "inventory.hpp"
#include "world.hpp"

using namespace voxel;
using ws::gameplay::MiningSession;
using ws::gameplay::get_dig_result;

namespace {

std::uint64_t pack_cell(int x, int y, int z) {
  return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(x)) << 32) |
         (static_cast<std::uint64_t>(static_cast<std::uint32_t>(y)) << 16) |
         static_cast<std::uint64_t>(static_cast<std::uint32_t>(z));
}

}  // namespace

TEST_CASE("mining: wooden pickaxe on stone completes and drops cobblestone") {
  World world;
  world.generate(0xC0FFEE);

  // Find a stone cell.
  int sx = -1, sy = -1, sz = -1;
  for (int x = 0; x < kWorldSizeX && sx < 0; ++x) {
    for (int z = 0; z < kWorldSizeZ && sx < 0; ++z) {
      const int surface = world.surface_height(x, z);
      for (int y = surface - 3; y >= 0 && sx < 0; --y) {
        if (world.block_at(x, y, z) == Block::stone) {
          sx = x; sy = y; sz = z;
        }
      }
    }
  }
  REQUIRE(sx >= 0);

  const auto dig = dig_target(Block::stone);
  const auto& tool = capability_of(Item::wooden_pickaxe);
  const auto result = get_dig_result(dig, tool);
  REQUIRE(result.mineable);
  REQUIRE(result.can_harvest);
  CHECK(result.dig_seconds == doctest::Approx(5.625f));  // 7.5 * 1.5 / 2.0

  MiningSession session;
  const auto key = pack_cell(sx, sy, sz);
  // Feed the session until completion.
  float elapsed = 0.0f;
  constexpr float dt = 1.0f / 60.0f;
  while (!session.completed() && elapsed < 10.0f) {
    session.update(dt, key, result);
    elapsed += dt;
  }
  CHECK(session.completed());
  CHECK(session.progress() == doctest::Approx(1.0f));

  // Take the completion and verify the drop.
  CHECK(session.take_completion());
  Inventory inv;
  const auto& def = block_def(Block::stone);
  CHECK(def.drop == Item::cobblestone);
  CHECK(def.drop_count == 1);
  (void)inv.add(def.drop, def.drop_count);
  // Verify the drop landed: scan slots for cobblestone.
  bool found = false;
  for (std::size_t i = 0; i < kInventorySize; ++i) {
    if (inv.slot(i).item == Item::cobblestone && !inv.slot(i).empty()) {
      CHECK(inv.slot(i).count == 1);
      found = true;
    }
  }
  CHECK(found);
}

TEST_CASE("mining: hand on iron_ore breaks slowly with no drop") {
  const auto dig = dig_target(Block::iron_ore);
  const auto result = get_dig_result(dig, ws::gameplay::kHand);
  REQUIRE(result.mineable);
  CHECK_FALSE(result.can_harvest);
  CHECK(result.dig_seconds == doctest::Approx(75.0f));  // 15 * 5.0 / 1.0

  MiningSession session;
  const auto key = pack_cell(0, 0, 0);
  // After 5 seconds we should be ~6.7% done.
  for (int i = 0; i < 300; ++i) session.update(1.0f / 60.0f, key, result);
  CHECK(session.progress() == doctest::Approx(5.0f / 75.0f).epsilon(0.01));
  CHECK_FALSE(session.completed());
}

TEST_CASE("mining: switching target mid-dig resets progress") {
  const auto dig = dig_target(Block::dirt);
  const auto result = get_dig_result(dig, ws::gameplay::kHand);
  REQUIRE(result.mineable);

  MiningSession session;
  const auto key_a = pack_cell(0, 0, 0);
  const auto key_b = pack_cell(1, 0, 0);

  // Accumulate on cell A.
  for (int i = 0; i < 30; ++i) session.update(1.0f / 60.0f, key_a, result);
  CHECK(session.progress() > 0.0f);

  // Switch to cell B - progress resets.
  session.update(1.0f / 60.0f, key_b, result);
  // After one frame on B, progress should be minimal.
  CHECK(session.progress() < 0.1f);
}

TEST_CASE("mining: tool at max_wear - 1 breaks and the slot empties") {
  Inventory inv;
  (void)inv.add_unstackable(Item::wooden_pickaxe);
  // Find the tool's slot.
  std::size_t tool_slot = kInventorySize;
  for (std::size_t i = 0; i < kInventorySize; ++i) {
    if (inv.slot(i).item == Item::wooden_pickaxe && !inv.slot(i).empty()) {
      tool_slot = i;
      break;
    }
  }
  REQUIRE(tool_slot < kInventorySize);

  // Wear it to max - 1.
  auto& slot = inv.mutable_slot(tool_slot);
  slot.wear = 59;
  CHECK(remaining_durability(slot, 60) == 1);

  // One more dig breaks it.
  const bool broke = damage_tool(slot, 60, 1);
  CHECK(broke);
  CHECK(slot.empty());
  CHECK(slot.count == 0);
}

TEST_CASE("mining: crack stages advance monotonically") {
  const auto dig = dig_target(Block::stone);
  const auto& tool = capability_of(Item::wooden_pickaxe);
  const auto result = get_dig_result(dig, tool);

  MiningSession session;
  const auto key = pack_cell(0, 0, 0);
  int last_stage = -1;
  constexpr float dt = 1.0f / 60.0f;
  float elapsed = 0.0f;
  while (!session.completed() && elapsed < 10.0f) {
    session.update(dt, key, result);
    elapsed += dt;
    const int stage = session.crack_stage(10);
    if (stage >= 0) {
      CHECK(stage >= last_stage);
      last_stage = stage;
    }
  }
  CHECK(session.completed());
  // The last stage should be at or near 9.
  CHECK(last_stage >= 7);
}

TEST_CASE("mining: cancel on release resets everything") {
  const auto dig = dig_target(Block::dirt);
  const auto result = get_dig_result(dig, ws::gameplay::kHand);

  MiningSession session;
  const auto key = pack_cell(0, 0, 0);
  for (int i = 0; i < 30; ++i) session.update(1.0f / 60.0f, key, result);
  CHECK(session.progress() > 0.0f);

  session.cancel();
  CHECK_FALSE(session.active());
  CHECK(session.progress() == 0.0f);
  CHECK(session.crack_stage(10) == -1);
}

TEST_CASE("mining: stone pickaxe digs iron_ore, wooden pickaxe cannot harvest") {
  const auto dig = dig_target(Block::iron_ore);
  const auto& wood = capability_of(Item::wooden_pickaxe);
  const auto& stone = capability_of(Item::stone_pickaxe);

  const auto wood_result = get_dig_result(dig, wood);
  CHECK(wood_result.mineable);
  CHECK_FALSE(wood_result.can_harvest);

  const auto stone_result = get_dig_result(dig, stone);
  CHECK(stone_result.mineable);
  CHECK(stone_result.can_harvest);
  CHECK(stone_result.dig_seconds < wood_result.dig_seconds);
}

TEST_CASE("mining: bench synthetic completion preserves cadence") {
  // The benchmark drives the session with a huge dt to complete in one step.
  const auto dig = dig_target(Block::stone);
  const auto& tool = capability_of(Item::iron_pickaxe);
  const auto result = get_dig_result(dig, tool);

  MiningSession session;
  const auto key = pack_cell(0, 0, 0);
  session.update(999.0f, key, result);
  CHECK(session.completed());
  CHECK(session.take_completion());
  // After taking, the session is re-armed for the next dig.
  CHECK_FALSE(session.completed());
  CHECK(session.progress() == 0.0f);
}
