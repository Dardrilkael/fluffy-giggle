#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <type_traits>

#include <ws/gameplay/tool_capabilities.hpp>

namespace {
using ws::gameplay::DigResult;
using ws::gameplay::DigTarget;
using ws::gameplay::kHand;
using ws::gameplay::MiningSession;
using ws::gameplay::ToolCapability;
using ws::gameplay::ToolGroup;
using ws::gameplay::get_dig_result;

constexpr ToolCapability kWoodenPick{ToolGroup::pickaxe, 1, 2.0f, 60};
constexpr ToolCapability kStonePick{ToolGroup::pickaxe, 2, 4.0f, 132};
constexpr ToolCapability kIronPick{ToolGroup::pickaxe, 3, 6.0f, 251};
constexpr ToolCapability kWoodenAxe{ToolGroup::axe, 1, 2.0f, 60};
constexpr ToolCapability kWoodenShovel{ToolGroup::shovel, 1, 2.0f, 60};
constexpr DigTarget kStone{7.5f, ToolGroup::pickaxe, 1, true};
constexpr DigTarget kIronOre{15.0f, ToolGroup::pickaxe, 2, true};
// Loose soil: a shovel is the fast tool, but the hand still harvests.
constexpr DigTarget kDirt{0.75f, ToolGroup::shovel, 0, false};

static_assert(std::is_trivially_copyable_v<ToolCapability>);
static_assert(std::is_trivially_copyable_v<DigResult>);
static_assert(std::is_trivially_copyable_v<MiningSession>);
}  // namespace

TEST_CASE("dig: a preferred tool buys speed without gating the drop") {
  const DigResult by_hand = get_dig_result(kDirt, kHand);
  const DigResult by_shovel = get_dig_result(kDirt, kWoodenShovel);
  CHECK(by_hand.can_harvest);
  CHECK(by_shovel.can_harvest);
  CHECK(by_shovel.dig_seconds == doctest::Approx(0.5625));  // 0.75*1.5/2
  CHECK(by_shovel.dig_seconds < by_hand.dig_seconds);
  // The wrong group neither speeds the dig nor costs the drop.
  const DigResult by_pick = get_dig_result(kDirt, kIronPick);
  CHECK(by_pick.can_harvest);
  CHECK(by_pick.dig_seconds == doctest::Approx(by_hand.dig_seconds));
}

TEST_CASE("dig: a required tool gates the drop and slows the hand") {
  const DigResult stone = get_dig_result(kStone, kHand);
  CHECK(stone.mineable);
  CHECK_FALSE(stone.can_harvest);
  CHECK(stone.dig_seconds == doctest::Approx(37.5));  // 7.5 * 5 / 1
  CHECK(stone.wear_cost == 0);

  const DigResult dirt = get_dig_result(kDirt, kHand);
  CHECK(dirt.can_harvest);
  CHECK(dirt.dig_seconds == doctest::Approx(1.125));  // 0.75 * 1.5
}

TEST_CASE("dig: the right tool is fast and harvests at its level") {
  const DigResult wood = get_dig_result(kStone, kWoodenPick);
  CHECK(wood.can_harvest);
  CHECK(wood.dig_seconds == doctest::Approx(5.625));  // 7.5 * 1.5 / 2
  CHECK(wood.wear_cost == 1);

  const DigResult iron = get_dig_result(kStone, kIronPick);
  CHECK(iron.dig_seconds == doctest::Approx(1.875));  // 7.5 * 1.5 / 6

  // Level 2 gate: a wooden pickaxe breaks iron ore without dropping it,
  // a stone pickaxe harvests it.
  CHECK_FALSE(get_dig_result(kIronOre, kWoodenPick).can_harvest);
  CHECK(get_dig_result(kIronOre, kStonePick).can_harvest);
  CHECK(get_dig_result(kIronOre, kIronPick).can_harvest);
  CHECK(get_dig_result(kIronOre, kWoodenPick).dig_seconds ==
        doctest::Approx(37.5));  // 15 * 5 / 2 - slow AND barren
}

TEST_CASE("dig: the wrong group pays full price and gains nothing") {
  const DigResult axe = get_dig_result(kStone, kWoodenAxe);
  CHECK_FALSE(axe.can_harvest);
  CHECK(axe.dig_seconds == doctest::Approx(37.5));
  CHECK(axe.wear_cost == 1);  // a real tool wears even on the wrong block
}

TEST_CASE("dig: hardness edges - instant, unmineable, zero-speed tool") {
  const DigTarget instant{0.0f, ToolGroup::none, 0};
  const DigResult now = get_dig_result(instant, kHand);
  CHECK(now.mineable);
  CHECK(now.can_harvest);
  CHECK(now.dig_seconds == 0.0f);

  const DigTarget liquid{-1.0f, ToolGroup::none, 0};
  const DigResult no = get_dig_result(liquid, kIronPick);
  CHECK_FALSE(no.mineable);
  CHECK_FALSE(no.can_harvest);
  CHECK(no.wear_cost == 0);

  const ToolCapability broken_speed{ToolGroup::pickaxe, 3, 0.0f, 10};
  CHECK(get_dig_result(kStone, broken_speed).dig_seconds ==
        doctest::Approx(11.25));  // a non-positive speed falls back to 1
}

TEST_CASE("mining: progress accumulates on one cell and completes once") {
  MiningSession session;
  const DigResult dig = get_dig_result(kDirt, kHand);  // 1.125 s
  CHECK_FALSE(session.active());
  CHECK(session.crack_stage(10) == -1);

  session.update(0.5f, 42, dig);
  CHECK(session.active());
  CHECK(session.progress() == doctest::Approx(0.5 / 1.125));
  CHECK_FALSE(session.completed());

  session.update(0.5f, 42, dig);
  CHECK(session.progress() == doctest::Approx(1.0 / 1.125));
  session.update(0.5f, 42, dig);
  CHECK(session.completed());
  CHECK(session.progress() == 1.0f);
  CHECK(session.take_completion());
  CHECK_FALSE(session.take_completion());  // latched, not repeating
  CHECK(session.progress() == 0.0f);       // re-armed for the next dig
}

TEST_CASE("mining: crack stages advance monotonically and clamp") {
  MiningSession session;
  const DigResult dig{true, true, 10.0f, 0};
  int previous = -1;
  for (int i = 0; i < 10; ++i) {
    session.update(1.0f, 7, dig);
    const int stage = session.crack_stage(10);
    CHECK(stage >= previous);
    CHECK(stage >= 0);
    CHECK(stage < 10);
    previous = stage;
  }
  CHECK(previous == 9);
  CHECK(session.crack_stage(0) == -1);
}

TEST_CASE("mining: target changes, releases and unmineable cells reset") {
  MiningSession session;
  const DigResult dig = get_dig_result(kDirt, kHand);
  session.update(0.9f, 1, dig);
  const float before = session.progress();
  CHECK(before > 0.0f);

  session.update(0.1f, 2, dig);  // aimed at another cell
  CHECK(session.progress() < before);
  CHECK(session.target_key() == 2);

  session.update(0.9f, 2, dig);
  session.cancel();  // button released / menu opened
  CHECK_FALSE(session.active());
  CHECK(session.progress() == 0.0f);
  CHECK(session.crack_stage(10) == -1);

  session.update(0.9f, 2, dig);
  session.update(0.1f, MiningSession::kNoTarget, dig);
  CHECK_FALSE(session.active());
  session.update(0.9f, 2, dig);
  session.update(0.1f, 2, DigResult{});  // unmineable target
  CHECK(session.progress() == 0.0f);
  CHECK_FALSE(session.completed());
}

TEST_CASE("mining: an instant block completes on the first update") {
  MiningSession session;
  const DigResult dig = get_dig_result(DigTarget{0.0f, ToolGroup::none, 0}, kHand);
  session.update(0.016f, 5, dig);
  CHECK(session.completed());
  CHECK(session.take_completion());
  CHECK_FALSE(session.completed());
}

TEST_CASE("mining: a tool swap mid-dig re-times without restarting") {
  MiningSession session;
  session.update(1.0f, 9, DigResult{true, true, 4.0f, 1});
  CHECK(session.progress() == doctest::Approx(0.25));
  session.update(0.0f, 9, DigResult{true, true, 2.0f, 1});
  CHECK(session.target_key() == 9);
  CHECK(session.progress() == doctest::Approx(0.5));
}
