// apps/voxel_game - menus.hpp: every modal screen's painting + hit
// resolution.
//
// The entry (title/world) menu, the pause menu, the settings panel and
// the inventory/crafting panels - extracted from main.cpp (T1.2). The
// layout + hit-test math for the pause menu lives in menu.hpp and for
// the settings sliders in settings_menu.hpp (both engine-free, pinned
// by the logic suite); this module owns the painting on top of them and
// the entry/inventory screens' own geometry + click resolution, which
// it exposes engine-free so the suite can pin them too.
//
// The shell executes the returned actions (start generation, enter the
// world, quit, swap slots, craft...) - the menus never touch the world
// loader, the session or the app.
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include <ws/ui/renderer2d.hpp>

#include "block_defs.hpp"
#include "inventory.hpp"
#include "menu.hpp"
#include "settings_menu.hpp"
#include "texture_atlas.hpp"

namespace voxel::menu_ui {

namespace r2d = ws::ui::r2d;
using UiRect = ws::ui::layout::Rect;

// --- the entry (title/world) menu ------------------------------------------

struct EntryWorld {
  std::uint64_t id = 0;
  std::string name;
  std::uint32_t seed = 0;
  std::int64_t last_played_unix_seconds = 0;
};

// Everything the entry menu paints and hit-tests against.
struct EntryModel {
  bool generating = false;        // a generation job is in flight
  bool preview_loaded = false;   // the optional PNG preview covers the list
  bool combined_rgb = false;     // preview tab: combined RGB vs raw RGBA
  bool saved_available = false;  // a saved map exists on disk
  std::uint32_t seed = 0xC0FFEEu;
  const std::string* status = nullptr;  // the status line (may be empty)
  std::vector<EntryWorld> worlds;
  std::uint64_t selected_world = 0;
  std::string world_name = "New World";
  int world_page = 0;
  bool catalog_busy = false;
};

// What one click on the entry screen asked for (engine-free resolution).
struct EntryAction {
  enum class Kind {
    None,          // nothing hit
    Generate,      // GENERATE / REGENERATE PNG
    LoadSaved,     // LOAD SAVED PNG / PREVIEW
    Play,          // PLAY WORLD
    Quit,          // QUIT GAME
    SeedDec,       // seed -
    SeedInc,       // seed +
    SeedRandom,    // seed randomize
    TabRaw,        // RAW RGBA preview tab
    TabRgb,        // COMBINED RGB preview tab
    ClosePreview,  // return from the optional PNG to the world list
    SelectWorld,   // world row; id identifies the stable manifest entry
    WorldPrevious, // previous world-list page
    WorldNext,     // next world-list page
    CreateWorld,   // create a stable-ID world from name + current seed
    ImportLegacy,  // index the existing seed-derived save without moving it
    RenameWorld,   // metadata-only rename of the selected stable ID
    DeleteWorld,   // worker-side native confirmation + recorded-file delete
  };
  Kind kind = Kind::None;
  std::uint64_t id = 0;
};

[[nodiscard]] EntryAction entry_click(const EntryModel& model,
                                      float frame_width,
                                      float frame_height, float mouse_x,
                                      float mouse_y);

// The title screen's full-frame background + panel painting (layer 10;
// the caller owns r2d::begin/end).
void draw_entry_background(bool preview_loaded, float frame_width,
                           float frame_height);
void draw_entry(const EntryModel& model, const r2d::Font& font,
                const r2d::Texture& preview_texture, float frame_width,
                float frame_height, float mouse_x, float mouse_y);

// --- the pause menu ---------------------------------------------------------
// The layout + hit test live in menu.hpp (engine-free, pinned by the
// logic suite); this side owns the painting.

void draw_pause(float frame_width, float frame_height, float mouse_x,
                float mouse_y, const r2d::Font& font);

// --- the settings panel -----------------------------------------------------

struct SettingsValues {
  float mouse_sensitivity = 0.0025f;
  float fov_degrees = 70.0f;
  float render_distance = 260.0f;
};

// One click's resolved slider (index 0 = sensitivity, 1 = FOV,
// 2 = render distance); index -1 = nothing hit.
struct SettingsClick {
  int index = -1;
  float value = 0.0f;
};
[[nodiscard]] SettingsClick settings_click(float frame_width,
                                           float frame_height,
                                           float mouse_x, float mouse_y);

void draw_settings(const SettingsValues& values, float frame_width,
                   float frame_height, const r2d::Font& font);

// --- the inventory + crafting panels ----------------------------------------

// Crafting panel geometry shared by draw + hit-test so they can never
// drift. 15 recipes in two columns of 8 rows; F-key shortcuts only for
// the first 12.
struct CraftPanel {
  static constexpr float kWidth = 560.0f;
  static constexpr float kHeight = 440.0f;
  static constexpr int kRows = 8;
  static constexpr int kMaxShortcuts = 12;
  [[nodiscard]] static float row_x(std::size_t index) {
    return 20.0f + static_cast<float>(index / kRows) * 268.0f;
  }
  [[nodiscard]] static float row_y(std::size_t index) {
    return 100.0f + static_cast<float>(index % kRows) * 38.0f;
  }
  static constexpr float kRowW = 258.0f;
  static constexpr float kRowH = 34.0f;
};

// What one click on the panels asked for (engine-free resolution).
struct InventoryAction {
  enum class Kind {
    None,          // nothing hit
    SelectHotbar,  // clicked a hotbar slot (index 0..8)
    SwapSlot,      // clicked a bag slot (index 9..26) - swap into hotbar
    Craft,         // clicked a recipe row (index = recipe)
  };
  Kind kind = Kind::None;
  int index = -1;
};
[[nodiscard]] InventoryAction inventory_click(bool inventory_view,
                                              float frame_width,
                                              float frame_height,
                                              float mouse_x,
                                              float mouse_y);

void draw_inventory(const Inventory& inventory, int hotbar,
                    bool inventory_view, const r2d::Font& font,
                    const std::array<r2d::Texture, atlas::kTileCount>& tiles,
                    float frame_width, float frame_height, float mouse_x,
                    float mouse_y);

}  // namespace voxel::menu_ui
