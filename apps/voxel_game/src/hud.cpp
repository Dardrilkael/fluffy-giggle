// apps/voxel_game - hud.cpp: the HUD's painting. See hud.hpp.
#include "hud.hpp"

#include <cstdio>

#include "item_defs.hpp"

namespace voxel::hud {
namespace r2d = ws::ui::r2d;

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

  // The crosshair: two crossing hairlines at the center.
  const float cx = frame_width * 0.5f;
  const float cy = frame_height * 0.5f;
  r2d::draw_line(cx - 7.0f, cy, cx + 7.0f, cy, 2.0f,
                 r2d::rgba(255, 255, 255, 220));
  r2d::draw_line(cx, cy - 7.0f, cx, cy + 7.0f, 2.0f,
                 r2d::rgba(255, 255, 255, 220));

  // Mining progress: a thin bar under the crosshair.
  if (mining.active() && mining.progress() > 0.0f) {
    const float bar_w = 60.0f;
    const float bar_h = 4.0f;
    const float bar_x = cx - bar_w * 0.5f;
    const float bar_y = cy + 14.0f;
    r2d::draw_quad(bar_x, bar_y, bar_w, bar_h, r2d::rgba(0, 0, 0, 140));
    r2d::draw_quad(bar_x, bar_y, bar_w * mining.progress(), bar_h,
                   r2d::rgba(255, 220, 80, 220));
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
      r2d::rgba(17, 21, 25, 218));
  for (int i = 0; i < kSlots; ++i) {
    const auto& slot = slots[static_cast<std::size_t>(i)];
    const float sx = slot.bounds.x;
    const float sy = slot.bounds.y;
    const float slot_size = slot.bounds.w;
    const bool selected = slot.index == context.hotbar;
    const auto& stack = inventory.slot(static_cast<std::size_t>(i));
    r2d::draw_rounded_quad(sx, sy, slot_size, slot_size, 6,
                           selected ? r2d::rgba(139, 177, 91, 255)
                                    : r2d::rgba(78, 87, 83, 255));
    r2d::draw_rounded_quad(sx + 2, sy + 2, slot_size - 4, slot_size - 4, 5,
                           selected ? r2d::rgba(35, 47, 34, 255)
                                    : r2d::rgba(31, 36, 40, 245));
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
                  ? r2d::rgba(80, 200, 60)
                  : frac > 0.25f ? r2d::rgba(220, 200, 50)
                                 : r2d::rgba(220, 60, 40);
          r2d::draw_quad(dur_x, dur_y, dur_w * frac, 3.0f, dur_color);
        }
      } else {
        char amount[8];
        std::snprintf(amount, sizeof(amount), "%u", stack.count);
        (void)r2d::draw_text(sx + 34, sy + 34, amount, font,
                            r2d::rgba(255, 255, 255));
      }
    }
    char key[2] = {static_cast<char>('1' + i), '\0'};
    (void)r2d::draw_text(sx + 5, sy + 4, key, font,
                         selected ? r2d::rgba(236, 246, 217)
                                  : r2d::rgba(170, 180, 174));
  }

  // Selected tool/item name, centered below the hotbar.
  {
    const auto& held =
        inventory.slot(static_cast<std::size_t>(context.hotbar));
    if (!held.empty()) {
      const char* name = items::name(held.item);
      (void)r2d::draw_text(cx - 40.0f, by - 24.0f, name, font,
                           r2d::rgba(230, 230, 225, 200));
    }
  }

  // The stats + help lines, top-left. The perf line carries the
  // instrumentation's last sample (frame phase means, the draw and body
  // counts) so the running game answers "where does the frame go"
  // without a debugger.
  char gpu_stats[64];
  if (!context.gpu_timing_supported) {
    std::snprintf(gpu_stats, sizeof(gpu_stats), "gpu n/a");
  } else if (!context.gpu_frame_valid) {
    std::snprintf(gpu_stats, sizeof(gpu_stats), "gpu pending");
  } else {
    std::snprintf(gpu_stats, sizeof(gpu_stats), "gpu %.2fms p95 %.2fms",
                  context.gpu_frame_ms, context.gpu_percentiles->p95_ms);
  }
  char stats[384];
  const auto p = player.position();
  std::snprintf(
      stats, sizeof(stats),
      "fps %u   pos %.1f %.1f %.1f   %s\n"
      "cpu %.2fms (phys %.2f mesh %.2f upload %.2f submit %.2f)\n"
      "%s   cpu p50/p95/p99 %.2f/%.2f/%.2fms  "
      "upload %.1f KB  mesh jobs %u  draws %u tris %u",
      context.fps, p.x, p.y, p.z, player.grounded() ? "ground" : "air",
      context.timings->total_ms, context.timings->physics_ms,
      context.timings->cpu_mesh_ms, context.timings->upload_ms,
      context.timings->draw_ms, gpu_stats,
      context.frame_percentiles->p50_ms,
      context.frame_percentiles->p95_ms, context.frame_percentiles->p99_ms,
      static_cast<double>(context.timings->upload_bytes) / 1024.0,
      context.timings->mesh_jobs, context.counters->draw_calls,
      context.counters->triangles);
  (void)r2d::draw_text(12.0f, 12.0f, stats, font, r2d::rgba(235, 235, 240));
  (void)r2d::draw_text(
      12.0f, 64.0f,
      "Hold LMB to mine - RMB place - 1-9 select - WASD move - space jump - "
      "shift sprint - E inventory - C crafting - P settings - F1-F12 craft - esc menu",
      font, r2d::rgba(160, 164, 174));

  if (context.recovery_notice != nullptr &&
      !context.recovery_notice->empty()) {
    constexpr float notice_height = 28.0f;
    const float notice_width = frame_width - 24.0f;
    r2d::draw_rounded_quad(12.0f, 88.0f, notice_width, notice_height, 5.0f,
                           r2d::rgba(65, 48, 20, 225));
    (void)r2d::draw_text(22.0f, 95.0f, context.recovery_notice->c_str(),
                         font, r2d::rgba(255, 221, 137));
  }
}

}  // namespace voxel::hud
