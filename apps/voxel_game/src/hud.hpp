// apps/voxel_game - hud.hpp: the in-world heads-up display.
//
// The crosshair + mining progress, the hotbar, the stats/help overlay -
// extracted from main.cpp's draw_hud/draw_item_icon (T1.2). Pure
// painting over r2d plus one small fps counter; every gameplay value it
// reads arrives through HudContext, so the HUD itself stays engine-free
// and cannot reach back into the session.
#pragma once

#include <array>
#include <chrono>
#include <cstdint>
#include <string>

#include <ws/ui/renderer2d.hpp>

#include "block_defs.hpp"
#include "inventory.hpp"
#include "perf.hpp"
#include "player.hpp"
#include "texture_atlas.hpp"
#include "world.hpp"

namespace voxel::captions { class Queue; }

namespace voxel::hud {

// Everything one frame's HUD paints. The shell fills it; the HUD reads.
struct HudContext {
  // Gameplay values.
  const Inventory* inventory = nullptr;
  int hotbar = 0;
  const ws::gameplay::MiningSession* mining = nullptr;
  const Player* player = nullptr;
  // The tile textures (icon art); nullptr = icons fall back to tints.
  const std::array<ws::ui::r2d::Texture, atlas::kTileCount>* tiles =
      nullptr;
  // The perf overlay's last sample + rolling percentiles.
  const perf::FrameTimings* timings = nullptr;
  const perf::Counters* counters = nullptr;
  const perf::FrameTimeWindow::Percentiles* frame_percentiles = nullptr;
  const perf::FrameTimeWindow::Percentiles* gpu_percentiles = nullptr;
  // The overlay's counted frames-per-second (FpsCounter).
  std::uint32_t fps = 0;
  // GPU timing availability (see the shell's renderer stats).
  bool gpu_timing_supported = false;
  bool gpu_frame_valid = false;
  float gpu_frame_ms = 0.0f;
  // Optional nonfatal persistence incident; the shell owns its visible clock.
  const std::string* recovery_notice = nullptr;
  const captions::Queue* caption_queue = nullptr;
  bool reduced_motion = false;
  bool debug_overlay_visible = false;
};

// One second of counted frames: the overlay's own clock.
class FpsCounter {
 public:
  // Call once per frame; returns true when the displayed value changed.
  bool tick() {
    ++frames_;
    const auto now = std::chrono::steady_clock::now();
    if (fps_clock_.time_since_epoch().count() == 0) {
      fps_clock_ = now;
      return false;
    }
    if (std::chrono::duration<float>(now - fps_clock_).count() >= 1.0f) {
      fps_ = frames_;
      frames_ = 0;
      fps_clock_ = now;
      return true;
    }
    return false;
  }
  [[nodiscard]] std::uint32_t fps() const noexcept { return fps_; }

 private:
  std::uint32_t fps_ = 0;
  std::uint32_t frames_ = 0;
  std::chrono::steady_clock::time_point fps_clock_{};
};

// Paints the whole HUD (crosshair, mining bar, hotbar, selected name,
// stats + help lines) at layer 10 (the caller owns r2d::begin/end).
void draw(const HudContext& context, const ws::ui::r2d::Font& font,
          float frame_width, float frame_height);

// The item's name in the active language. The string table owns the return.
[[nodiscard]] const char* display_name(Item item) noexcept;

// The atlas tiles of an item's isometric cube icon: the lit top face and the
// tile shared by both side faces. false for items with no block look
// (sticks, coal, ingots, tools), which use hand-built pixel art instead.
[[nodiscard]] bool block_icon_tiles(Item item, int& top_tile,
                                    int& side_tile) noexcept;

// One inventory icon: a lit isometric cube for block items, or hand-built
// pixel art for crafted materials (sticks, coal, ingots, tools by tier).
void draw_item_icon(Item item, float x, float y, float size,
                     const ws::ui::r2d::Font& font,
                     const std::array<ws::ui::r2d::Texture,
                                     atlas::kTileCount>& tiles);

}  // namespace voxel::hud
