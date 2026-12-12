// apps/voxel_game - hud.cpp: the HUD's painting. See hud.hpp.
#include "hud.hpp"

#include <algorithm>
#include <cstdio>

#include "item_defs.hpp"
#include "ui_theme.hpp"

namespace voxel::hud {
namespace r2d = ws::ui::r2d;
namespace theme = voxel::ui_theme;

void draw_item_icon(Item item, float x, float y, float size,
                    const r2d::Font& font,
                    const std::array<r2d::Texture, atlas::kTileCount>&
                        tiles) {
  (void)font;
  const int tile = items::icon_tile(item);
  if (tile >= 0 && tile < atlas::kTileCount) {
    r2d::draw_quad(x, y, size, size, r2d::rgba(255, 255, 255),
                   tiles[static_cast<std::size_t>(tile)]);
  } else {
    // Crafted items have no world tile; keep their fallback silhouettes
    // square and pixel-like so they match the block textures around them.
    r2d::draw_quad(x, y, size, size, items::tint(item));
    if (item == Item::sticks) {
      r2d::draw_line(x + size * 0.25f, y + size * 0.78f,
                     x + size * 0.76f, y + size * 0.20f, 4.0f,
                     r2d::rgba(226, 184, 119));
      r2d::draw_line(x + size * 0.40f, y + size * 0.85f,
                     x + size * 0.90f, y + size * 0.28f, 3.0f,
                     r2d::rgba(150, 105, 62));
    } else {
      r2d::draw_quad(x + size * 0.12f, y + size * 0.34f,
                     size * 0.76f, size * 0.34f,
                     r2d::rgba(235, 239, 245));
    }
  }
}

void draw(const HudContext& context, const r2d::Font& font,
          float frame_width, float frame_height) {
  if (font.empty()) return;

  const Inventory& inventory = *context.inventory;
  const auto& mining = *context.mining;
  const Player& player = *context.player;
  constexpr int kSlots = hotbar::kSlots;

  // The familiar four-stroke crosshair, with a dark underlay for contrast
  // against both the sky and bright terrain.
  const float cx = frame_width * 0.5f;
  const float cy = frame_height * 0.5f;
  r2d::draw_line(cx - 7.0f, cy, cx + 7.0f, cy, 3.5f,
                 r2d::rgba(0, 0, 0, 190));
  r2d::draw_line(cx, cy - 7.0f, cx, cy + 7.0f, 3.5f,
                 r2d::rgba(0, 0, 0, 190));
  r2d::draw_line(cx - 7.0f, cy, cx + 7.0f, cy, 1.5f,
                 r2d::rgba(255, 255, 255, 255));
  r2d::draw_line(cx, cy - 7.0f, cx, cy + 7.0f, 1.5f,
                 r2d::rgba(255, 255, 255, 255));

  // Square, outlined mining progress bar, tucked just below the crosshair.
  if (mining.active() && mining.progress() > 0.0f) {
    constexpr float bar_w = 62.0f;
    constexpr float bar_h = 6.0f;
    const float bar_x = cx - bar_w * 0.5f;
    const float bar_y = cy + 15.0f;
    r2d::draw_quad(bar_x - 2.0f, bar_y - 2.0f, bar_w + 4.0f,
                   bar_h + 4.0f, r2d::rgba(0, 0, 0, 220));
    r2d::draw_quad(bar_x, bar_y, bar_w, bar_h,
                   r2d::rgba(36, 36, 36, 240));
    r2d::draw_quad(bar_x + 1.0f, bar_y + 1.0f,
                   std::max(0.0f, (bar_w - 2.0f) * mining.progress()),
                   bar_h - 2.0f, r2d::rgba(196, 177, 55, 255));
  }

  // The nine-slot hotbar uses the same geometry as mouse-wheel selection.
  // Each slot is a hard-edged well; selection is the bright white frame
  // familiar from Minecraft-style voxel HUDs.
  const auto slots = hotbar::layout(frame_width, frame_height);
  const float bx = slots.front().bounds.x;
  const float by = slots.front().bounds.y;
  const float bar_w = hotbar::kSlotStep * kSlots;
  r2d::draw_quad(bx - 7.0f, by - 7.0f, bar_w + 14.0f,
                 hotbar::kSlotSize + 14.0f,
                 r2d::rgba(0, 0, 0, 154));
  r2d::draw_quad(bx - 7.0f, by - 7.0f, bar_w + 14.0f, 2.0f,
                 r2d::rgba(180, 180, 180, 165));
  r2d::draw_quad(bx - 7.0f, by + hotbar::kSlotSize + 5.0f,
                 bar_w + 14.0f, 2.0f, r2d::rgba(0, 0, 0, 210));

  for (int i = 0; i < kSlots; ++i) {
    const auto& slot = slots[static_cast<std::size_t>(i)];
    const float sx = slot.bounds.x;
    const float sy = slot.bounds.y;
    const float slot_size = slot.bounds.w;
    const bool selected = slot.index == context.hotbar;
    const auto& stack = inventory.slot(static_cast<std::size_t>(i));

    theme::draw_hotbar_slot(sx, sy, slot_size, selected);
    if (!stack.empty() && context.tiles != nullptr) {
      draw_item_icon(stack.item, sx + 9.0f, sy + 8.0f, 32.0f, font,
                     *context.tiles);
      if (is_tool_item(stack.item)) {
        const auto max_wear = max_wear_of(stack.item);
        if (max_wear > 0) {
          const auto remaining = remaining_durability(stack, max_wear);
          const float fraction = static_cast<float>(remaining) /
                                 static_cast<float>(max_wear);
          const float dur_x = sx + 6.0f;
          const float dur_y = sy + slot_size - 8.0f;
          const float dur_w = slot_size - 12.0f;
          r2d::draw_quad(dur_x, dur_y, dur_w, 3.0f,
                         r2d::rgba(0, 0, 0, 235));
          const auto durability_color =
              fraction > 0.5f
                  ? r2d::rgba(91, 190, 72, 255)
                  : fraction > 0.25f
                        ? r2d::rgba(211, 179, 54, 255)
                        : r2d::rgba(190, 55, 48, 255);
          r2d::draw_quad(dur_x, dur_y, dur_w * fraction, 3.0f,
                         durability_color);
        }
      } else {
        char amount[8]{};
        std::snprintf(amount, sizeof(amount), "%u", stack.count);
        // Black offset first, then the white number, as in classic item UI.
        (void)r2d::draw_text(sx + 35.0f, sy + 35.0f, amount, font,
                            r2d::rgba(0, 0, 0, 230));
        (void)r2d::draw_text(sx + 34.0f, sy + 34.0f, amount, font,
                            r2d::rgba(255, 255, 255, 255));
      }
    }
  }

  // Brief held-item name above the hotbar, on a translucent black plate.
  const auto& held =
      inventory.slot(static_cast<std::size_t>(context.hotbar));
  if (!held.empty()) {
    const char* name = items::name(held.item);
    const float name_width = r2d::draw_text(-1000.0f, -1000.0f, name, font);
    const float tag_width = name_width + 20.0f;
    const float tag_x = cx - tag_width * 0.5f;
    r2d::draw_quad(tag_x, by - 29.0f, tag_width, 22.0f,
                   r2d::rgba(0, 0, 0, 172));
    (void)r2d::draw_text(tag_x + 10.0f, by - 24.0f, name, font,
                         r2d::rgba(255, 255, 255, 255));
  }

  if (context.debug_overlay_visible) {
    // F3 exposes diagnostics; none of the performance data is permanently
    // stamped over the normal play view.
    char gpu_stats[64]{};
    if (!context.gpu_timing_supported) {
      std::snprintf(gpu_stats, sizeof(gpu_stats), "GPU n/a");
    } else if (!context.gpu_frame_valid) {
      std::snprintf(gpu_stats, sizeof(gpu_stats), "GPU pending");
    } else {
      std::snprintf(gpu_stats, sizeof(gpu_stats), "GPU %.2f ms  P95 %.2f ms",
                    context.gpu_frame_ms, context.gpu_percentiles->p95_ms);
    }

    char stats[512]{};
    const auto p = player.position();
    std::snprintf(
        stats, sizeof(stats),
        "FPS %u   |   POS %.1f %.1f %.1f   |   %s\n"
        "CPU %.2f ms  |  PHYS %.2f  MESH %.2f  UPLOAD %.2f  DRAW %.2f\n"
        "%s  |  CPU P50/P95/P99 %.1f/%.1f/%.1f ms\n"
        "UPLOAD %.1f KB  |  JOBS %u  |  DRAWS %u  |  TRIS %u",
        context.fps, p.x, p.y, p.z, player.grounded() ? "GROUND" : "AIR",
        context.timings->total_ms, context.timings->physics_ms,
        context.timings->cpu_mesh_ms, context.timings->upload_ms,
        context.timings->draw_ms, gpu_stats,
        context.frame_percentiles->p50_ms,
        context.frame_percentiles->p95_ms, context.frame_percentiles->p99_ms,
        static_cast<double>(context.timings->upload_bytes) / 1024.0,
        context.timings->mesh_jobs, context.counters->draw_calls,
        context.counters->triangles);
    const float stats_width =
        std::min(900.0f, std::max(0.0f, frame_width - 24.0f));
    r2d::draw_quad(10.0f, 10.0f, stats_width, 84.0f,
                   r2d::rgba(0, 0, 0, 212));
    r2d::draw_quad(10.0f, 10.0f, 3.0f, 84.0f, theme::accent());
    (void)r2d::draw_text(22.0f, 16.0f, stats, font,
                         r2d::rgba(255, 255, 255, 255));
    (void)r2d::draw_text(22.0f, 76.0f, "F3  HIDE DIAGNOSTICS", font,
                         r2d::rgba(208, 208, 208, 255));
  }

  if (context.recovery_notice != nullptr &&
      !context.recovery_notice->empty()) {
    constexpr float notice_height = 30.0f;
    const float notice_width =
        std::min(900.0f, std::max(0.0f, frame_width - 24.0f));
    r2d::draw_quad(10.0f, 110.0f, notice_width, notice_height,
                   r2d::rgba(37, 28, 19, 232));
    r2d::draw_quad(10.0f, 110.0f, 3.0f, notice_height,
                   r2d::rgba(194, 145, 75, 255));
    (void)r2d::draw_text(20.0f, 117.0f, context.recovery_notice->c_str(),
                         font, r2d::rgba(255, 224, 170, 255));
  }
}

}  // namespace voxel::hud
