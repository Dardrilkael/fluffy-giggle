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
#include <cstddef>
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

inline constexpr std::size_t kEntryWorldRows = 5;

// The title screen's complete geometry. Painting and click resolution both
// read this one struct, so a button can never be drawn somewhere other than
// where it is hit-tested. Computed from the frame size alone.
struct EntryLayout {
  UiRect panel{};
  UiRect logo{};            // band above the panel; h == 0 when hidden
  float logo_cell = 0.0f;   // block size of the VOXEL logo; 0 = no logo
  float left_x = 0.0f;      // world column
  float left_w = 0.0f;
  float right_x = 0.0f;     // seed + actions column
  float right_w = 0.0f;
  std::array<UiRect, kEntryWorldRows> world_rows{};
  UiRect page_previous{};
  UiRect page_next{};
  UiRect page_label{};
  UiRect name_field{};
  // create, import, rename, delete
  std::array<UiRect, 4> world_actions{};
  // preview mode (replaces the world list)
  UiRect tab_raw{};
  UiRect tab_rgb{};
  UiRect close_preview{};
  UiRect preview{};
  // seed row: decrement, increment, randomize (+ the read-only value well)
  std::array<UiRect, 3> seed_controls{};
  UiRect seed_field{};
  UiRect legend{};
  // generate, load saved, play, quit
  std::array<UiRect, 4> buttons{};
  UiRect status{};
};
[[nodiscard]] EntryLayout entry_layout(float frame_width, float frame_height);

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
  Language language = Language::english;
  float ui_scale = 1.0f;
  ColorPalette color_palette = ColorPalette::standard;
  bool captions = false;
  bool reduced_motion = false;
  bool toggle_mining = false;
  bool toggle_sprint = false;
};

// One click's resolved slider (index 0 = sensitivity, 1 = FOV,
// 2 = render distance); index -1 = nothing hit.
struct SettingsClick {
  int index = -1;
  float value = 0.0f;
  bool cycle_language = false;
  int control = -1;
  int scroll_delta = 0;
  bool activate = false;
};
[[nodiscard]] SettingsClick settings_click(float frame_width,
                                           float frame_height,
                                           float mouse_x, float mouse_y,
                                           int scroll = 0);

void draw_settings(const SettingsValues& values, float frame_width,
                   float frame_height, const r2d::Font& font,
                   float mouse_x = -1.0f, float mouse_y = -1.0f,
                   int scroll = 0, int focus = -1);

// --- the inventory + crafting panels ----------------------------------------

// Crafting panel geometry shared by draw + hit-test so they can never
// drift. 15 recipes in two columns of 8 rows; F1/F2/F4-F12 cover the
// first eleven, leaving F3 exclusively for diagnostics.
struct CraftPanel {
  static constexpr float kWidth = 708.0f;
  static constexpr float kHeight = 500.0f;
  static constexpr int kRows = 8;
  static constexpr int kMaxShortcuts = 11;
  static constexpr float kRowW = 324.0f;
  static constexpr float kRowH = 42.0f;
  [[nodiscard]] static float row_x(std::size_t index) {
    return 24.0f + static_cast<float>(index / kRows) * 336.0f;
  }
  [[nodiscard]] static float row_y(std::size_t index) {
    return 82.0f + static_cast<float>(index % kRows) * 46.0f;
  }
};

// Inventory panel geometry, shared by draw + hit-test. Slots are addressed
// by VISUAL index (0..26, row-major: two storage rows, then the hotbar row);
// backing_index() maps that to the inventory's own slot number (hotbar =
// 0..8, storage = 9..26) so the panel can show storage above the hotbar
// without disturbing the backing order.
struct InventoryPanel {
  static constexpr float kWidth = 716.0f;
  static constexpr float kHeight = 340.0f;
  static constexpr float kSlot = 48.0f;
  static constexpr float kStep = 54.0f;
  static constexpr float kGridX = 28.0f;
  static constexpr float kStorageY = 82.0f;
  static constexpr float kStorageRowStep = 54.0f;
  static constexpr float kHotbarY = 226.0f;
  static constexpr int kColumns = 9;

  [[nodiscard]] static UiRect panel(float frame_width, float frame_height) {
    return {(frame_width - kWidth) * 0.5f, (frame_height - kHeight) * 0.5f,
            kWidth, kHeight};
  }
  [[nodiscard]] static int backing_index(int visual) {
    const int col = visual % kColumns;
    const int row = visual / kColumns;
    return row < 2 ? 9 + row * kColumns + col : col;
  }
  [[nodiscard]] static UiRect slot_rect(float frame_width, float frame_height,
                                        int visual) {
    const UiRect p = panel(frame_width, frame_height);
    const int col = visual % kColumns;
    const int row = visual / kColumns;
    const float y = row < 2 ? kStorageY + static_cast<float>(row) *
                                              kStorageRowStep
                            : kHotbarY;
    return {p.x + kGridX + static_cast<float>(col) * kStep, p.y + y, kSlot,
            kSlot};
  }
  // The "selected item" card at the right of the grid.
  [[nodiscard]] static UiRect inspector(float frame_width,
                                        float frame_height) {
    const UiRect p = panel(frame_width, frame_height);
    return {p.x + 524.0f, p.y + 58.0f, kWidth - 524.0f - 28.0f,
            kHotbarY + kSlot - 58.0f};
  }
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
