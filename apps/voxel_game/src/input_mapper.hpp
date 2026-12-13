// apps/voxel_game - input_mapper.hpp: the input seam between the shell
// and the game.
//
// ONE place translates raw platform input - GLFW key/button state (the
// ws::input::InputFrame), mouse-move event deltas and modal clicks -
// into semantic INTENTS the gameplay session and the shell's state
// machine consume. Extracted from main.cpp's on_event/on_update (T1.2)
// so translation rules are pinned by the headless suite instead of
// living inside the app class.
//
// What it owns:
//   - the key-code table (the input.hpp contract: printables = ASCII),
//   - the look-delta accumulator (differences between successive
//     MouseMovedEvents; the platform seam exposes no pointer lock, so
//     consecutive deltas are the motion whatever the absolute position
//     is),
//   - the menu click (a left press while modal UI owns the screen),
//   - the live absolute pointer (menus hit-test it).
//
// What it does NOT own: the UI state machine decides WHEN gameplay
// input accumulates (game_state.hpp passes the predicate in); the
// session consumes the intents; the shell applies state transitions.
#pragma once

#include <algorithm>
#include <ws/input/input.hpp>

#include "hotbar.hpp"
#include "inventory.hpp"  // kRecipes
#include "player.hpp"
#include "settings.hpp"
#include "tool_defs.hpp"

namespace voxel::input {

// GLFW key codes (input.hpp's contract: printables match ASCII).
inline constexpr int kKeyW = 87;
inline constexpr int kKeyA = 65;
inline constexpr int kKeyS = 83;
inline constexpr int kKeyD = 68;
inline constexpr int kKeySpace = 32;
inline constexpr int kKeyShiftL = 340;  // GLFW_KEY_LEFT_SHIFT
inline constexpr int kKey1 = 49;
inline constexpr int kKeyE = 69;
inline constexpr int kKeyC = 67;
inline constexpr int kKeyP = 80;
inline constexpr int kKeyEsc = 256;
inline constexpr int kKeyEnter = 257;
inline constexpr int kKeyTab = 258;
inline constexpr int kKeyRight = 262;
inline constexpr int kKeyLeft = 263;
inline constexpr int kKeyDown = 264;
inline constexpr int kKeyUp = 265;
inline constexpr int kKeyF1 = 290;
inline constexpr int kKeyF3 = kKeyF1 + 2;
// F1/F2 select recipes 0/1, F3 is diagnostics only, and F4-F12 select
// recipes 2-10. Later recipes remain click-only.
inline constexpr int kCraftShortcuts = 11;

[[nodiscard]] constexpr int craft_recipe_for_function_key(int key) noexcept {
  const int function_key = key - kKeyF1 + 1;
  if (function_key == 1 || function_key == 2) return function_key - 1;
  if (function_key >= 4 && function_key <= 12) return function_key - 2;
  return -1;
}

// The inverse mapping shared by input dispatch and the recipe keycaps.
[[nodiscard]] constexpr int craft_function_key_for_recipe(
    std::size_t recipe) noexcept {
  if (recipe >= static_cast<std::size_t>(kCraftShortcuts)) return 0;
  return recipe < 2 ? static_cast<int>(recipe) + 1
                    : static_cast<int>(recipe) + 2;
}

// One frame's semantic input: everything the gameplay session and the
// shell's overlay keys asked for. The movement half IS the controller's
// MoveInput (no per-frame conversion); the rest are the session's and
// the shell's own verbs.
struct Intents {
  voxel::Player::MoveInput move{};
  bool mine_held = false;   // LMB held (mining accrues while held)
  bool place = false;      // RMB pressed this frame
  int hotbar_select = -1;  // 0..8 (keys 1-9), or -1
  int craft_shortcut = -1; // recipe index 0..10 (F1/F2/F4-F12), or -1
  // The shell's overlay keys (the state machine applies these).
  bool toggle_pause = false;
  bool toggle_settings = false;
  bool toggle_inventory = false;
  bool toggle_crafting = false;
  bool toggle_debug_overlay = false;
  // Modal keyboard navigation. Gamepad bindings remain T8.2's input layer.
  int menu_focus_delta = 0;
  int menu_adjust = 0;
  bool menu_activate = false;
};

class Mapper {
 public:
  // on_event's MouseMoved: accumulate the delta while gameplay owns the
  // pointer (the predicate comes from the state machine - paused or
  // modal frames accumulate nothing), and always track the absolute
  // position (the menus hit-test the live OS pointer).
  void mouse_moved(float x, float y, bool gameplay_input) {
    if (gameplay_input && have_last_mouse_) {
      look_dx_ += x - last_mouse_x_;
      look_dy_ += y - last_mouse_y_;
    }
    have_last_mouse_ = true;
    last_mouse_x_ = x;
    last_mouse_y_ = y;
    mouse_x_ = x;
    mouse_y_ = y;
  }

  // on_event's MouseButtonPressed: a left press while modal UI owns the
  // screen is the menu's click. Returns true when modal UI consumed it
  // (the frame's break/place pass must never see it).
  bool mouse_button_pressed(bool left_button, bool modal_ui) {
    if (!modal_ui) return false;
    if (left_button) clicked_ = true;
    return left_button;
  }

  // esc/pause/resume re-anchors the accumulator: while paused, deltas
  // were not accumulated but events kept arriving - drop any motion the
  // resume could otherwise read as one giant turn.
  void reset_look() noexcept {
    look_dx_ = 0.0f;
    look_dy_ = 0.0f;
  }

  // on_update reads one frame's raw input and produces the intents,
  // consuming the accumulated look deltas (the next frame starts fresh).
  // The scripted benchmark overrides the movement half separately; the
  // shell passes bench's MoveInput in when running, null otherwise.
  [[nodiscard]] Intents consume(const ws::input::InputFrame& input,
                                const Player::MoveInput* scripted_move,
                                const Settings& settings = {},
                                bool gameplay_input = true) {
    Intents out{};
    if (!gameplay_input || !settings.toggle_mining) mine_latched_ = false;
    if (!gameplay_input || !settings.toggle_sprint) sprint_latched_ = false;
    if (!gameplay_input) {
      look_dx_ = 0.0f;
      look_dy_ = 0.0f;
    } else if (scripted_move != nullptr) {
      out.move = *scripted_move;
    } else {
      out.move.forward = input.key_down[kKeyW];
      out.move.back = input.key_down[kKeyS];
      out.move.left = input.key_down[kKeyA];
      out.move.right = input.key_down[kKeyD];
      out.move.jump = input.key_pressed[kKeySpace];
      if (settings.toggle_sprint && input.key_pressed[kKeyShiftL]) {
        sprint_latched_ = !sprint_latched_;
      }
      out.move.sprint = settings.toggle_sprint
                            ? sprint_latched_ : input.key_down[kKeyShiftL];
      out.move.look_dx = look_dx_;
      out.move.look_dy = look_dy_;
      look_dx_ = 0.0f;
      look_dy_ = 0.0f;
    }
    // The benchmark drives the same input path but not the buttons:
    // a scripted frame never mines or places through the mouse. Toggle
    // latches use press edges and are reset whenever a modal owns input.
    const bool scripted = scripted_move != nullptr;
    if (gameplay_input && !scripted && settings.toggle_mining &&
        input.mouse_pressed[0]) {
      mine_latched_ = !mine_latched_;
    }
    out.mine_held = gameplay_input && !scripted &&
        (settings.toggle_mining ? mine_latched_ : input.mouse_down[0]);
    out.place = gameplay_input && !scripted && input.mouse_pressed[1];
    for (int i = 0; i < voxel::hotbar::kSlots; ++i) {
      if (input.key_pressed[kKey1 + i]) out.hotbar_select = i;
    }
    const int shortcuts =
        std::min(kCraftShortcuts, static_cast<int>(kRecipes.size()));
    for (int i = 0; i < shortcuts; ++i) {
      const int function_key = craft_function_key_for_recipe(
          static_cast<std::size_t>(i));
      if (input.key_pressed[kKeyF1 + function_key - 1]) {
        out.craft_shortcut = i;
      }
    }
    out.toggle_pause = input.key_pressed[kKeyEsc];
    out.toggle_settings = input.key_pressed[kKeyP];
    out.toggle_inventory = input.key_pressed[kKeyE];
    out.toggle_crafting = input.key_pressed[kKeyC];
    out.toggle_debug_overlay = input.key_pressed[kKeyF3];
    out.menu_focus_delta = input.key_pressed[kKeyTab] ||
                           input.key_pressed[kKeyDown]
                               ? 1
                               : (input.key_pressed[kKeyUp] ? -1 : 0);
    out.menu_adjust = input.key_pressed[kKeyRight]
                          ? 1 : (input.key_pressed[kKeyLeft] ? -1 : 0);
    out.menu_activate = input.key_pressed[kKeyEnter] ||
                        input.key_pressed[kKeySpace];
    return out;
  }

  // The menu click latch: consumed by the frame that reads it.
  [[nodiscard]] bool take_click() noexcept {
    const bool was = clicked_;
    clicked_ = false;
    return was;
  }

  [[nodiscard]] float mouse_x() const noexcept { return mouse_x_; }
  [[nodiscard]] float mouse_y() const noexcept { return mouse_y_; }
  [[nodiscard]] bool look_pending() const noexcept {
    return look_dx_ != 0.0f || look_dy_ != 0.0f;
  }

 private:
  float look_dx_ = 0.0f;
  float look_dy_ = 0.0f;
  float last_mouse_x_ = 0.0f;
  float last_mouse_y_ = 0.0f;
  float mouse_x_ = 0.0f;
  float mouse_y_ = 0.0f;
  bool have_last_mouse_ = false;
  bool clicked_ = false;
  bool mine_latched_ = false;
  bool sprint_latched_ = false;
};

}  // namespace voxel::input
