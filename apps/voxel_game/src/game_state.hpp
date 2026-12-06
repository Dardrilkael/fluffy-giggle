// apps/voxel_game - game_state.hpp: the app's UI state machine.
//
// Engine-free (pure data + transitions) so the headless logic suite
// pins the whole transition table; main.cpp keeps only the frame's
// paint/input dispatch. This replaces the old flat flag set
// (entry_menu_ / paused_ / inventory_open_ / crafting_open_ /
// settings_open_) and the repeated `!entry && !paused && !inv && ...`
// condition chains in on_event with ONE place that decides what owns
// the cursor and the gameplay input.
//
// The states, one per screen the player can be looking at:
//   EntryMenu  - the title/world screen; no world simulation at all.
//   Playing    - in the world; the game owns the hidden cursor.
//   Paused     - the pause overlay; simulation frozen, OS cursor.
//   Inventory  - the inventory panel (modal, OS cursor).
//   Crafting   - the crafting panel (modal, OS cursor).
//   Settings   - the settings panel (modal, OS cursor; opened from
//                play with P or from pause with the menu).
//
// Invariants the suite pins:
//   - exactly one state is active at any time (the flags could disagree);
//   - only Playing feeds gameplay input (look deltas, movement, mining);
//   - every non-Playing state shows modal UI and captures clicks;
//   - Inventory and Crafting are mutually exclusive (opening one
//     closes the other, the old E/C behavior);
//   - Settings is reachable from Playing and Paused and closes to
//     wherever it was opened from.
#pragma once

namespace voxel::game {

enum class GameState : unsigned char {
  EntryMenu,
  Playing,
  Paused,
  Inventory,
  Crafting,
  Settings,
};

class StateMachine {
 public:
  // Construction starts at the title screen, like the app before any
  // world is previewed.
  StateMachine() = default;
  explicit StateMachine(GameState start) : current_(start) {}

  [[nodiscard]] GameState current() const noexcept { return current_; }

  // ONE place deciding input ownership: only Playing hands raw input
  // to the simulation (the controller tick, look deltas, mining).
  [[nodiscard]] bool gameplay_input() const noexcept {
    return current_ == GameState::Playing;
  }

  // ONE place deciding modal UI: every state except Playing (and the
  // entry screen's own panels, which are its whole screen) captures
  // clicks and shows the OS cursor. EntryMenu is modal by definition -
  // the title screen owns every click.
  [[nodiscard]] bool modal_ui() const noexcept {
    return current_ != GameState::Playing;
  }

  // --- transitions -------------------------------------------------------

  // PLAY WORLD: the title screen's explicit transition into gameplay.
  void enter_world() noexcept {
    if (current_ == GameState::EntryMenu) current_ = GameState::Playing;
  }

  // Back to the title screen (quit-to-title; also where a dead app
  // parks).
  void to_entry_menu() noexcept { current_ = GameState::EntryMenu; }

  // ESC in play: toggle the pause overlay. ESC in Settings closes the
  // panel first (the old "settings eats esc" behavior).
  void esc_pressed() noexcept {
    switch (current_) {
      case GameState::Settings: current_ = settings_return_; break;
      case GameState::Playing: current_ = GameState::Paused; break;
      case GameState::Paused: current_ = GameState::Playing; break;
      default: break;  // EntryMenu / Inventory / Crafting keep esc local
    }
  }

  // P: toggle the settings panel from any gameplay screen except the
  // pause overlay (the original P handler ran wherever the pause menu
  // did not); it remembers where to return when the panel closes.
  void toggle_settings() noexcept {
    if (current_ == GameState::Settings) {
      current_ = settings_return_;
    } else if (current_ != GameState::EntryMenu &&
               current_ != GameState::Paused) {
      settings_return_ = current_;
      current_ = GameState::Settings;
    }
  }

  // E: toggle the inventory panel; opening it closes crafting (and
  // resumes play when leaving).
  void toggle_inventory() noexcept {
    if (current_ == GameState::Inventory) {
      current_ = GameState::Playing;
    } else if (current_ == GameState::Playing ||
               current_ == GameState::Crafting) {
      current_ = GameState::Inventory;
    }
  }

  // C: toggle the crafting panel; opening it closes inventory.
  void toggle_crafting() noexcept {
    if (current_ == GameState::Crafting) {
      current_ = GameState::Playing;
    } else if (current_ == GameState::Playing ||
               current_ == GameState::Inventory) {
      current_ = GameState::Crafting;
    }
  }

  // The pause menu's Resume button: back to play from Paused (or from
  // any overlay the menu can cover).
  void resume() noexcept {
    if (current_ != GameState::EntryMenu) current_ = GameState::Playing;
  }

 private:
  GameState current_ = GameState::EntryMenu;
  // Where Settings closes back to (Playing or Paused).
  GameState settings_return_ = GameState::Playing;
};

}  // namespace voxel::game
