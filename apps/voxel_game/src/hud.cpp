// apps/voxel_game - hud.cpp: the HUD's painting. See hud.hpp.
#include "hud.hpp"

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
    // Crafted non-block items have no matching world texture.
    r2d::draw_rounded_quad(x, y, size, size, 5.0f, items::tint(item));
    if (item == Item::sticks) {
      r2d::draw_line(x + size * 0.25f, y + size * 0.78f,
                     x + size * 0.76f, y + size * 0.20f, 4.0f,
                     r2d::rgba(226, 184, 119));
      r2d::draw_line(x + size * 0.40f, y + size * 0.85f,
                     x + size * 0.90f, y + size * 0.28f, 3.0f,
                     r2d::rgba(150, 105, 62));
    } else {
      r2d::draw_rounded_quad(x + size * 0.12f, y + size * 0.34f,
                             size * 0.76f, size * 0.34f, 4.0f,
                             r2d::rgba(235, 239, 245));
    }
  }
}

void draw(const HudContext& context, const r2d::Font& font,
          float frame_width, float frame_height) {
  if (font.empty()) {
    return;
  }
  const Inventory& inventory = *context.inventory;
  const auto& mining = *context.mining;
  const Player& player = *context.player;
  constexpr int kSlots = hotbar::kSlots;

  // A restrained crosshair with a dark under-stroke stays readable over
  // both bright sky and shaded terrain.
  const float cx = frame_width * 0.5f;
  const float cy = frame_height * 0.5f;
  r2d::draw_line(cx - 7.0f, cy, cx + 7.0f, cy, 3.5f,
                 r2d::rgba(8, 12, 12, 180));
  r2d::draw_line(cx, cy - 7.0f, cx, cy + 7.0f, 3.5f,
                 r2d::rgba(8, 12, 12, 180));
  r2d::draw_line(cx - 7.0f, cy, cx + 7.0f, cy, 1.5f,
                 theme::text_primary());
  r2d::draw_line(cx, cy - 7.0f, cx, cy + 7.0f, 1.5f,
                 theme::text_primary());

  // Mining feedback uses the same bronze/gold accent as other in-game
  // feedback instead of a bright, unrelated yellow.
  if (mining.active() && mining.progress() > 0.0f) {
    const float bar_w = 60.0f;
    const float bar_h = 4.0f;
    const float bar_x = cx - bar_w * 0.5f;
    const float bar_y = cy + 14.0f;
    r2d::draw_rounded_quad(bar_x - 2.0f, bar_y - 2.0f, bar_w + 4.0f,
                           bar_h + 4.0f, 3.0f, theme::panel_shadow());
    r2d::draw_rounded_quad(bar_x, bar_y, bar_w, bar_h, 2.0f,
                           theme::panel_inset());
    r2d::draw_rounded_quad(bar_x, bar_y, bar_w * mining.progress(), bar_h,
                           2.0f, r2d::rgba(196, 157, 83, 255));
  }

  // Compact, texture-backed hotbar. Geometry and pointer hit testing
  // share hotbar.hpp, so the HUD and input cannot drift apart.
  const auto slots = hotbar::layout(frame_width, frame_height);
  const float bx = slots.front().bounds.x;
  const float by = slots.front().bounds.y;
  const float bar_w = hotbar::kSlotStep * kSlots;
  r2d::draw_rounded_quad(
      bx - hotbar::kPanelPadding, by - 7.0f,
      bar_w + 2.0f * hotbar::kPanelPadding, hotbar::kPanelHeight, 9,
      r2d::rgba(17, 23, 23, 232));
  r2d::draw_quad(bx - hotbar::kPanelPadding + 10.0f, by - 7.0f,
                 bar_w + 2.0f * hotbar::kPanelPadding - 20.0f, 1.5f,
                 theme::divider());
  for (int i = 0; i < kSlots; ++i) {
    const auto& slot = slots[static_cast<std::size_t>(i)];
    const float sx = slot.bounds.x;
    const float sy = slot.bounds.y;
    const float slot_size = slot.bounds.w;
    const bool selected = slot.index == context.hotbar;
    const auto& stack = inventory.slot(static_cast<std::size_t>(i));
    r2d::draw_rounded_quad(sx, sy, slot_size, slot_size, 6,
                           selected ? theme::accent_bright()
                                    : r2d::rgba(77, 91, 82, 255));
    r2d::draw_rounded_quad(sx + 2, sy + 2, slot_size - 4, slot_size - 4, 5,
                           selected ? r2d::rgba(28, 42, 30, 255)
                                    : theme::panel_inset());
    if (!stack.empty() && context.tiles != nullptr) {
      draw_item_icon(stack.item, sx + 9, sy + 8, 32, font,
                     *context.tiles);
      // Tools show a durability bar instead of a count.
      if (is_tool_item(stack.item)) {
        const auto max_wear = max_wear_of(stack.item);
        if (max_wear > 0) {
          const auto remaining =
              remaining_durability(stack, max_wear);
          const float frac = static_cast<float>(remaining) /
                             static_cast<float>(max_wear);
          const float dur_x = sx + 6.0f;
          const float dur_y = sy + slot_size - 8.0f;
          const float dur_w = slot_size - 12.0f;
          r2d::draw_quad(dur_x, dur_y, dur_w, 3.0f, r2d::rgba(0, 0, 0, 160));
          // Green -> yellow -> red as wear increases.
          const auto dur_color =
              frac > 0.5f
                  ? r2d::rgba(116, 164, 86, 255)
                  : frac > 0.25f ? r2d::rgba(190, 151, 76, 255)
                                 : theme::danger();
          r2d::draw_quad(dur_x, dur_y, dur_w * frac, 3.0f, dur_color);
        }
      } else {
        char amount[8];
        std::snprintf(amount, sizeof(amount), "%u", stack.count);
        (void)r2d::draw_text(sx + 35, sy + 35, amount, font,
                            r2d::rgba(5, 8, 8, 210));
        (void)r2d::draw_text(sx + 34, sy + 34, amount, font,
                            theme::text_primary());
      }
    }
    char key[2] = {static_cast<char>('1' + i), '\0'};
    (void)r2d::draw_text(sx + 5, sy + 4, key, font,
                         selected ? theme::text_primary()
                                  : theme::text_muted());
  }

  // Selected tool/item name, centered below the hotbar.
  {
    const auto& held =
        inventory.slot(static_cast<std::size_t>(context.hotbar));
    if (!held.empty()) {
      const char* name = items::name(held.item);
      const float name_width = r2d::draw_text(-1000.0f, -1000.0f, name, font);
      const float tag_width = name_width + 20.0f;
      const float tag_x = cx - tag_width * 0.5f;
      r2d::draw_rounded_quad(tag_x, by - 29.0f, tag_width, 22.0f, 5.0f,
                             r2d::rgba(17, 23, 23, 218));
      (void)r2d::draw_text(tag_x + 10.0f, by - 24.0f, name, font,
                           theme::text_primary());
    }
  }

  if (context.debug_overlay_visible) {
    // The full performance HUD is opt-in (F3) so normal play remains clear.
    char gpu_stats[64];
    if (!context.gpu_timing_supported) {
      std::snprintf(gpu_stats, sizeof(gpu_stats), "GPU n/a");
    } else if (!context.gpu_frame_valid) {
      std::snprintf(gpu_stats, sizeof(gpu_stats), "GPU pending");
    } else {
      std::snprintf(gpu_stats, sizeof(gpu_stats), "GPU %.2f ms  P95 %.2f ms",
                    context.gpu_frame_ms, context.gpu_percentiles->p95_ms);
    }
    char stats[512];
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
    r2d::draw_rounded_quad(10.0f, 10.0f, stats_width, 82.0f, 7.0f,
                           r2d::rgba(13, 19, 19, 220));
    r2d::draw_rounded_quad(10.0f, 10.0f, 3.0f, 82.0f, 2.0f,
                           theme::accent());
    (void)r2d::draw_text(22.0f, 16.0f, stats, font,
                         theme::text_primary());
    (void)r2d::draw_text(22.0f, 75.0f, "F3  HIDE DIAGNOSTICS", font,
                         theme::text_muted());
  } else {
    char status[48]{};
    std::snprintf(status, sizeof(status), "FPS %u  |  F3 DIAGNOSTICS",
                  context.fps);
    r2d::draw_rounded_quad(10.0f, 10.0f, 168.0f, 25.0f, 5.0f,
                           r2d::rgba(13, 19, 19, 160));
    (void)r2d::draw_text(18.0f, 15.0f, status, font,
                         theme::text_secondary());
    constexpr const char* kControls =
        "WASD MOVE  |  LMB MINE  |  RMB PLACE  |  E INVENTORY  |  C CRAFT  |  P SETTINGS  |  ESC PAUSE";
    const float controls_width =
        std::min(760.0f, std::max(0.0f, frame_width - 24.0f));
    r2d::draw_rounded_quad(10.0f, 42.0f, controls_width, 25.0f, 5.0f,
                           r2d::rgba(13, 19, 19, 150));
    (void)r2d::draw_text(18.0f, 47.0f, kControls, font,
                         theme::text_secondary());
  }

  if (context.recovery_notice != nullptr &&
      !context.recovery_notice->empty()) {
    constexpr float notice_height = 30.0f;
    const float notice_width = std::min(900.0f, std::max(0.0f, frame_width - 24.0f));
    r2d::draw_rounded_quad(10.0f, 131.0f, notice_width, notice_height, 5.0f,
                           r2d::rgba(67, 47, 27, 230));
    r2d::draw_rounded_quad(10.0f, 131.0f, 3.0f, notice_height, 2.0f,
                           r2d::rgba(194, 145, 75, 255));
    (void)r2d::draw_text(20.0f, 138.0f, context.recovery_notice->c_str(),
                         font, r2d::rgba(245, 220, 163, 255));
  }
}

}  // namespace voxel::hud
