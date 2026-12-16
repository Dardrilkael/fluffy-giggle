// apps/voxel_game - screens.hpp: the per-state frame bodies.
//
// The shell's state dispatch lives in game_state.hpp (which screen is
// up) and main.cpp (the hook skeleton); THIS module owns each screen's
// frame body - the entry menu's run, the settings/pause/inventory
// overlays, and the playing frame's 3D half (T1.2). Everything arrives
// through Context: the module bundle the app owns. The functions are
// plain free functions over that bundle, so the composition stays
// visible and testable without another object layer.
#pragma once

#include <array>

#include <ws/ui/renderer2d.hpp>

#include "bench.hpp"
#include "game_state.hpp"
#include "gameplay_session.hpp"
#include "hud.hpp"
#include "input_mapper.hpp"
#include "menus.hpp"
#include "perf.hpp"
#include "persistence/world_browser.hpp"
#include "renderer.hpp"
#include "settings_menu.hpp"
#include "texture_atlas.hpp"
#include "world_loader.hpp"

namespace voxel::screens {

namespace r2d = ws::ui::r2d;
namespace r3d = ws::ui::r3d;

// The shell's module bundle (built once; the app owns every pointee).
struct Context {
  session::Session* session = nullptr;
  VoxelRenderer* renderer = nullptr;
  input::Mapper* input = nullptr;
  loader::WorldLoader* loader = nullptr;
  settings_menu::Settings* settings = nullptr;
  settings_menu::Navigation* settings_navigation = nullptr;
  game::StateMachine* state = nullptr;
  bench::ShadowFlags* shadow_flags = nullptr;
  std::array<r2d::Texture, atlas::kTileCount>* tiles = nullptr;
  r2d::Texture* terrain_atlas = nullptr;
  r2d::Font* font = nullptr;
  r3d::Mesh* target_outline = nullptr;
  // The entry screen's own state.
  bool* world_loaded = nullptr;
  bool* preview_loaded = nullptr;
  r2d::Texture* preview_texture = nullptr;
  bool* combined_rgb = nullptr;
  persistence::WorldBrowser* worlds = nullptr;
  std::string* world_name = nullptr;
  int* world_page = nullptr;
  bool* play_requested = nullptr;
  // A quit asked for mid-frame (the pause/entry menu's quit); the
  // shell honors it with request_stop() at the frame's end.
  bool* quit_requested = nullptr;
};

// The title screen: resolves the click (menus.hpp's engine-free hit
// test) against the loader/preview state and executes it, then paints.
void run_entry(const Context& context, float frame_width, float frame_height);

// The modal overlays (world painted beneath, HUD + panel above).
void run_settings(const Context& context, const input::Intents& intents,
                  const hud::HudContext& hud, float frame_width,
                  float frame_height);
void run_paused(const Context& context, const hud::HudContext& hud,
                float frame_width, float frame_height);
void run_inventory(const Context& context, const input::Intents& intents,
                   const hud::HudContext& hud, float frame_width,
                   float frame_height);

// The playing frame's 3D half: sky, world, target outline and crack
// overlay (counters null = the modal frames' cheaper variant).
// Returns the draw pass's cost in ms.
[[nodiscard]] float draw_world_frame(const Context& context, float frame_width,
                                     float frame_height,
                                     perf::Counters* counters);

// The overlay keys -> state transitions + cursor/look bookkeeping.
// Returns true when any overlay key fired (the shell then re-syncs the
// cursor mode - state_.modal_ui() changed).
[[nodiscard]] bool apply_overlay_keys(const Context& context,
                                      const input::Intents& intents);

// Uploads a completed explicit PNG preview. Play itself never needs this.
void refresh_completed_preview(const Context& context);

// Rebuilds the preview files + texture from the saved map and marks
// the preview loaded (the on_setup and LOAD SAVED paths). Throws on
// failure; the caller reports through the loader's status line.
void load_saved_preview(const Context& context, const char* ready_status);

}  // namespace voxel::screens
