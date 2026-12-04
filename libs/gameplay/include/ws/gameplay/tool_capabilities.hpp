#pragma once

// Tool capabilities, the dig calculation and held-button mining progress.
//
// Content-free rules: the game owns its block/tool vocabularies and tables
// and hands this header plain values. Everything here is constexpr/inline
// over plain structs - no allocation, virtual dispatch, string comparison
// or registry lookup in the mining loop.
//
// THE DIG MODEL (one formula, seconds):
//   dig_seconds = hardness * (can_harvest ? 1.5 : 5.0) / speed
//   speed       = tool.speed when the tool's group matches the target's
//                 mining group, else 1.0 (bare hands and wrong tools are
//                 equally slow; only the right tool is fast)
//   can_harvest = !target.requires_tool, or the tool matches the group AND
//                 meets its mining level
// The mining group is the PREFERRED tool: it buys speed on anything.
// requires_tool is the separate, stronger claim that drops are gated on
// the right group and level - dirt has a preferred shovel but still drops
// by hand, stone drops nothing without a pickaxe.
// A completed dig always breaks the block; can_harvest decides whether it
// drops anything. hardness < 0 means not mineable at all (air, liquids);
// hardness == 0 breaks instantly. Any real tool (max_wear > 0) pays one
// wear per completed dig, including a dig it was the wrong tool for.

#include <cstdint>

namespace ws::gameplay {

// `hand` marks a bare-hand capability; `none` marks a target with no
// preferred tool group. They are distinct so a hand is never "the right
// tool" for a group-less block - it is simply never penalized for one.
enum class ToolGroup : std::uint8_t { hand, none, pickaxe, axe, shovel };

struct ToolCapability {
  ToolGroup group = ToolGroup::hand;
  std::uint8_t level = 0;
  float speed = 1.0f;
  std::uint16_t max_wear = 0;  // 0 = unbreakable (the hand)
};

inline constexpr ToolCapability kHand{ToolGroup::hand, 0, 1.0f, 0};

struct DigTarget {
  float hardness = 0.0f;  // < 0: not mineable; 0: instant
  ToolGroup mining_group = ToolGroup::none;  // the preferred (fast) tool
  std::uint8_t mining_level = 0;
  bool requires_tool = false;  // drops gated on group + level
};

struct DigResult {
  bool mineable = false;
  bool can_harvest = false;
  float dig_seconds = 0.0f;
  std::uint16_t wear_cost = 0;
};

[[nodiscard]] constexpr DigResult get_dig_result(
    const DigTarget& target, const ToolCapability& tool) noexcept {
  if (target.hardness < 0.0f) return {};
  const bool group_matches = tool.group == target.mining_group;
  const bool can_harvest =
      !target.requires_tool ||
      (group_matches && tool.level >= target.mining_level);
  const float speed =
      group_matches && tool.speed > 0.0f ? tool.speed : 1.0f;
  const auto wear =
      static_cast<std::uint16_t>(tool.max_wear > 0 ? 1 : 0);
  if (target.hardness == 0.0f) return {true, can_harvest, 0.0f, wear};
  const float seconds =
      target.hardness * (can_harvest ? 1.5f : 5.0f) / speed;
  return {true, can_harvest, seconds, wear};
}

// Held-button mining progress for one cell at a time.
//
// The app owns the button, the raycast and the world edit; this owns the
// clock. Feed it every frame the button is held: the same target key keeps
// accumulating, a different key (or an unmineable target, or kNoTarget)
// resets to zero. Completion latches until take_completion(), which also
// re-arms the clock for the next dig on the same key.
class MiningSession {
 public:
  static constexpr std::uint64_t kNoTarget = ~std::uint64_t{0};

  void cancel() noexcept {
    key_ = kNoTarget;
    elapsed_ = 0.0f;
    dig_seconds_ = 0.0f;
    completed_ = false;
  }

  void update(float dt_seconds, std::uint64_t target_key,
              const DigResult& dig) noexcept {
    if (target_key == kNoTarget || !dig.mineable || dt_seconds < 0.0f) {
      cancel();
      return;
    }
    if (target_key != key_) {
      cancel();
      key_ = target_key;
    }
    // A tool swap mid-dig re-times the same cell instead of restarting it.
    dig_seconds_ = dig.dig_seconds;
    if (completed_) return;
    if (dig_seconds_ <= 0.0f) {
      completed_ = true;
      return;
    }
    elapsed_ += dt_seconds;
    if (elapsed_ >= dig_seconds_) {
      elapsed_ = dig_seconds_;
      completed_ = true;
    }
  }

  [[nodiscard]] bool active() const noexcept { return key_ != kNoTarget; }
  [[nodiscard]] std::uint64_t target_key() const noexcept { return key_; }
  [[nodiscard]] bool completed() const noexcept { return completed_; }

  // Consumes the latch: true exactly once per completed dig.
  bool take_completion() noexcept {
    if (!completed_) return false;
    elapsed_ = 0.0f;
    completed_ = false;
    return true;
  }

  [[nodiscard]] float progress() const noexcept {
    if (dig_seconds_ <= 0.0f) return completed_ ? 1.0f : 0.0f;
    const float p = elapsed_ / dig_seconds_;
    return p < 1.0f ? p : 1.0f;
  }

  // -1 when there is nothing to draw yet, else [0, stage_count).
  [[nodiscard]] int crack_stage(int stage_count) const noexcept {
    if (stage_count <= 0 || !active() || progress() <= 0.0f) return -1;
    const int stage = static_cast<int>(progress() * stage_count);
    return stage < stage_count ? stage : stage_count - 1;
  }

 private:
  std::uint64_t key_ = kNoTarget;
  float elapsed_ = 0.0f;
  float dig_seconds_ = 0.0f;
  bool completed_ = false;
};

}  // namespace ws::gameplay
