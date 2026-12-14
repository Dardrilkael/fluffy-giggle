// apps/voxel_game - hud.cpp: the HUD's painting. See hud.hpp.
#include "hud.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "item_defs.hpp"
#include "item_localization.hpp"
#include "captions.hpp"
#include "ui_theme.hpp"

namespace voxel::hud {
namespace r2d = ws::ui::r2d;
namespace theme = voxel::ui_theme;

namespace {

using theme::Color;

constexpr Color kWood = theme::rgb(132, 92, 54);
constexpr Color kWoodLight = theme::rgb(186, 140, 86);

struct Tier {
  Color base;
  Color light;
  Color dark;
};

// Tool head colours by tier (1 wood, 2 stone, 3 iron). These are drawn
// here rather than read from items::tint so the icons never depend on how
// a tint constant was packed.
[[nodiscard]] Tier tier_of(Item item) {
  switch (capability_of(item).level) {
    case 1:
      return {theme::rgb(178, 130, 78), theme::rgb(220, 176, 114),
              theme::rgb(116, 80, 44)};
    case 2:
      return {theme::rgb(150, 153, 162), theme::rgb(204, 206, 214),
              theme::rgb(92, 95, 106)};
    default:
      return {theme::rgb(214, 220, 232), theme::rgb(250, 252, 255),
              theme::rgb(134, 142, 162)};
  }
}

// Pixel-art icons for items with no world texture, drawn on a 16x16 grid
// scaled to `size` so they sit comfortably beside the block textures.
void draw_crafted_icon(Item item, float x, float y, float size) {
  const float u = size / 16.0f;
  const auto px = [&](float ix, float iy, float iw, float ih, Color c) {
    r2d::draw_quad(x + ix * u, y + iy * u, iw * u, ih * u, c);
  };
  // A diagonal 2-px stick rising to the upper right.
  const auto handle = [&](int steps, int x0, int y0) {
    for (int i = 0; i < steps; ++i) {
      px(static_cast<float>(x0 + i), static_cast<float>(y0 - i), 2.0f, 2.0f,
         kWood);
      px(static_cast<float>(x0 + i), static_cast<float>(y0 - i), 1.0f, 1.0f,
         kWoodLight);
    }
  };

  if (item == Item::sticks) {
    handle(8, 2, 12);
    handle(8, 5, 14);
    return;
  }
  if (item == Item::coal) {
    const Color mid = theme::rgb(56, 58, 70);
    const Color dark = theme::rgb(30, 31, 38);
    const Color hi = theme::rgb(112, 116, 134);
    px(5.0f, 3.0f, 7.0f, 1.0f, theme::kInk);
    px(3.0f, 4.0f, 10.0f, 1.0f, theme::kInk);
    px(2.0f, 5.0f, 12.0f, 6.0f, theme::kInk);
    px(3.0f, 11.0f, 10.0f, 1.0f, theme::kInk);
    px(5.0f, 12.0f, 7.0f, 1.0f, theme::kInk);
    px(4.0f, 4.0f, 8.0f, 1.0f, mid);
    px(3.0f, 5.0f, 10.0f, 5.0f, mid);
    px(3.0f, 10.0f, 10.0f, 1.0f, dark);
    px(4.0f, 11.0f, 8.0f, 1.0f, dark);
    px(4.0f, 5.0f, 3.0f, 1.0f, hi);
    px(4.0f, 6.0f, 1.0f, 2.0f, hi);
    px(9.0f, 5.0f, 2.0f, 1.0f, hi);
    px(8.0f, 7.0f, 3.0f, 2.0f, dark);
    px(5.0f, 9.0f, 2.0f, 1.0f, dark);
    return;
  }
  if (item == Item::iron_ingot) {
    const Color base = theme::rgb(206, 211, 223);
    const Color light = theme::rgb(244, 247, 252);
    const Color dark = theme::rgb(128, 135, 152);
    px(2.0f, 7.0f, 12.0f, 6.0f, theme::kInk);
    px(5.0f, 5.0f, 9.0f, 3.0f, theme::kInk);
    px(5.0f, 6.0f, 8.0f, 2.0f, light);
    px(3.0f, 8.0f, 10.0f, 4.0f, base);
    px(3.0f, 8.0f, 10.0f, 1.0f, light);
    px(3.0f, 11.0f, 10.0f, 1.0f, dark);
    px(12.0f, 6.0f, 1.0f, 6.0f, dark);
    return;
  }
  if (is_tool_item(item)) {
    const Tier t = tier_of(item);
    switch (tool_of(item)) {
      case Tool::wooden_pickaxe:
      case Tool::stone_pickaxe:
      case Tool::iron_pickaxe:
        handle(9, 2, 13);
        px(5.0f, 2.0f, 9.0f, 2.0f, t.base);
        px(4.0f, 3.0f, 2.0f, 3.0f, t.base);
        px(13.0f, 3.0f, 2.0f, 3.0f, t.base);
        px(5.0f, 2.0f, 9.0f, 1.0f, t.light);
        px(4.0f, 5.0f, 2.0f, 1.0f, t.dark);
        px(13.0f, 5.0f, 2.0f, 1.0f, t.dark);
        return;
      case Tool::wooden_axe:
      case Tool::stone_axe:
      case Tool::iron_axe:
        handle(9, 2, 13);
        px(9.0f, 2.0f, 4.0f, 2.0f, t.base);
        px(8.0f, 4.0f, 6.0f, 3.0f, t.base);
        px(9.0f, 2.0f, 4.0f, 1.0f, t.light);
        px(13.0f, 3.0f, 1.0f, 4.0f, t.light);
        px(8.0f, 6.0f, 6.0f, 1.0f, t.dark);
        return;
      case Tool::wooden_shovel:
      case Tool::stone_shovel:
      case Tool::iron_shovel:
        handle(8, 2, 13);
        px(10.0f, 1.0f, 3.0f, 1.0f, t.light);
        px(9.0f, 2.0f, 5.0f, 3.0f, t.base);
        px(10.0f, 5.0f, 3.0f, 1.0f, t.dark);
        px(9.0f, 2.0f, 1.0f, 3.0f, t.light);
        return;
      default:
        break;
    }
  }
  // Unknown crafted item: a plain tinted chip so it is still visible.
  px(2.0f, 2.0f, 12.0f, 12.0f, theme::kInk);
  px(3.0f, 3.0f, 10.0f, 10.0f, items::tint(item));
}

// The held-item name tag appears when the selection or the held item changes,
// holds for a moment, then fades - like the classic block-game hotbar.
struct HeldTagState {
  int slot = -1;
  int item = -1;
  double since = 0.0;
};

HeldTagState& held_tag_state() {
  static HeldTagState state;
  return state;
}

constexpr double kTagHoldSeconds = 2.6;
constexpr double kTagFadeSeconds = 0.8;

}  // namespace

bool block_icon_tiles(Item item, int& top_tile, int& side_tile) noexcept {
  Block block{};
  if (items::to_block(item, block)) {
    // placeable items map through the same (block, face) table the mesher reads
  } else if (item == Item::iron_ore) {
    block = Block::iron_ore;
  } else {
    return false;
  }
  const auto row = static_cast<std::size_t>(block);
  top_tile = atlas::kTileFor[row][0];
  side_tile = atlas::kTileFor[row][2];
  return top_tile >= 0 && top_tile < atlas::kTileCount && side_tile >= 0 &&
         side_tile < atlas::kTileCount;
}

const char* display_name(Item item) noexcept {
  return text::item_name(item);
}

void draw_item_icon(Item item, float x, float y, float size,
                    const r2d::Font& font,
                    const std::array<r2d::Texture, atlas::kTileCount>&
                        tiles) {
  (void)font;
  int top = -1;
  int side = -1;
  if (block_icon_tiles(item, top, side)) {
    // A soft contact shadow grounds the cube in its slot.
    theme::rect(x + size * 0.2f, y + size * 0.93f, size * 0.6f,
                std::max(1.0f, std::floor(size / 16.0f)),
                theme::rgb(0, 0, 0, 70));
    theme::draw_iso_cube(x, y, size, tiles[static_cast<std::size_t>(top)],
                         tiles[static_cast<std::size_t>(side)],
                         tiles[static_cast<std::size_t>(side)]);
  } else {
    draw_crafted_icon(item, x, y, size);
  }
}

void draw(const HudContext& context, const r2d::Font& font,
          float frame_width, float frame_height) {
  if (font.empty()) return;

  const Inventory& inventory = *context.inventory;
  const auto& mining = *context.mining;
  const Player& player = *context.player;
  constexpr int kSlots = hotbar::kSlots;
  const float lh = font.line_height();

  // Crosshair: a pixel-aligned plus with a centre gap, outlined so it reads
  // over bright sky and dark caves alike.
  const float cx = std::floor(frame_width * 0.5f);
  const float cy = std::floor(frame_height * 0.5f);
  {
    struct Arm {
      float x, y, w, h;
    };
    const Arm arms[4] = {{cx - 10.0f, cy - 1.0f, 7.0f, 2.0f},
                         {cx + 3.0f, cy - 1.0f, 7.0f, 2.0f},
                         {cx - 1.0f, cy - 10.0f, 2.0f, 7.0f},
                         {cx - 1.0f, cy + 3.0f, 2.0f, 7.0f}};
    for (const Arm& a : arms) {
      theme::rect(a.x - 1.0f, a.y - 1.0f, a.w + 2.0f, a.h + 2.0f,
                  theme::rgb(0, 0, 0, 150));
    }
    // The arms warm toward gold as the block gives way.
    const float warm = (mining.active() && mining.progress() > 0.0f)
                           ? (context.reduced_motion
                                  ? 1.0f
                                  : std::min(1.0f, mining.progress()))
                           : 0.0f;
    const Color arm_color =
        theme::mix(theme::rgb(255, 255, 255, 236), theme::kGold, warm);
    for (const Arm& a : arms) {
      theme::rect(a.x, a.y, a.w, a.h, arm_color);
    }
  }

  // Mining progress: a framed bar under the crosshair that warms from
  // amber to green as the block gives way.
  if (mining.active() && mining.progress() > 0.0f) {
    constexpr float bar_w = 72.0f;
    constexpr float bar_h = 8.0f;
    const float bar_x = cx - bar_w * 0.5f;
    const float bar_y = cy + 18.0f;
    const float t = std::min(1.0f, mining.progress());
    theme::rect(bar_x - 2.0f, bar_y - 2.0f, bar_w + 4.0f, bar_h + 4.0f,
                theme::rgb(0, 0, 0, 120));
    const auto palette = theme::palette_for(theme::active_palette);
    const Color fill = context.reduced_motion
        ? palette.mining_progress
        : theme::mix(palette.mining_progress,
                     theme::active_palette == ColorPalette::colorblind_safe
                         ? palette.gold : theme::rgb(122, 214, 92), t);
    theme::draw_progress(bar_x, bar_y, bar_w, bar_h, t, fill);
  }

  // The nine-slot hotbar. Geometry comes from the shared layout, the same
  // rects the mouse wheel / click selection uses.
  const auto slots = hotbar::layout(frame_width, frame_height);
  const float bx = slots.front().bounds.x;
  const float by = slots.front().bounds.y;
  const float slot_size = hotbar::kSlotSize;
  const float content_w =
      hotbar::kSlotStep * static_cast<float>(kSlots - 1) + slot_size;
  const float plate_x = bx - 8.0f;
  const float plate_y = by - 8.0f;
  const float plate_w = content_w + 16.0f;
  const float plate_h = slot_size + 16.0f;
  theme::rect(plate_x + 2.0f, plate_y + 4.0f, plate_w, plate_h,
              theme::rgb(0, 0, 0, 56));
  theme::notched(plate_x, plate_y, plate_w, plate_h, 2.0f,
                 theme::rgb(0, 0, 0, 176));
  theme::notched(plate_x + 1.0f, plate_y + 1.0f, plate_w - 2.0f,
                 plate_h - 2.0f, 1.0f, theme::rgb(30, 33, 44, 184));
  theme::rect(plate_x + 2.0f, plate_y + 1.0f, plate_w - 4.0f, 1.0f,
              theme::with_alpha(theme::kStoneLight, 120));
  theme::rect(plate_x + 2.0f, plate_y + plate_h - 2.0f, plate_w - 4.0f, 1.0f,
              theme::rgb(0, 0, 0, 130));
  theme::rect(plate_x + 1.0f, plate_y + 3.0f, 1.0f, plate_h - 6.0f,
              theme::with_alpha(theme::kStoneLight, 60));
  theme::rect(plate_x + plate_w - 2.0f, plate_y + 3.0f, 1.0f, plate_h - 6.0f,
              theme::rgb(0, 0, 0, 90));

  // Unselected slots first, the selected one last so its frame and glow
  // sit on top of its neighbours.
  for (int pass = 0; pass < 2; ++pass) {
    for (int i = 0; i < kSlots; ++i) {
      const auto& slot = slots[static_cast<std::size_t>(i)];
      const bool selected = slot.index == context.hotbar;
      if ((pass == 1) != selected) continue;
      const float sx = slot.bounds.x;
      const float sy = slot.bounds.y;
      const float size = slot.bounds.w;
      const auto& stack = inventory.slot(static_cast<std::size_t>(i));

      theme::draw_hotbar_slot(sx, sy, size, selected);
      {
        char number[2] = {static_cast<char>('1' + i), '\0'};
        theme::draw_label(font, sx + 4.0f, sy + 2.0f, number,
                          selected ? theme::kCream : theme::kTextMuted);
      }
      if (stack.empty() || context.tiles == nullptr) continue;
      draw_item_icon(stack.item, sx + 9.0f, sy + 8.0f, 32.0f, font,
                     *context.tiles);
      if (is_tool_item(stack.item)) {
        const auto max_wear = max_wear_of(stack.item);
        if (max_wear > 0) {
          const auto remaining = remaining_durability(stack, max_wear);
          const float fraction = static_cast<float>(remaining) /
                                 static_cast<float>(max_wear);
          theme::draw_progress(sx + 6.0f, sy + size - 9.0f, size - 12.0f,
                               5.0f, fraction,
                               theme::durability_color(fraction));
        }
      } else if (stack.count > 1) {
        theme::draw_stack_count(font, sx, sy, size, stack.count);
      }
    }
  }

  // Held-item name tag above the hotbar; tools add a durability line.
  const auto& held =
      inventory.slot(static_cast<std::size_t>(context.hotbar));
  const double now = theme::animation_seconds();
  HeldTagState& tag_state = held_tag_state();
  const int held_key = held.empty() ? -1 : static_cast<int>(held.item);
  if (tag_state.slot != context.hotbar || tag_state.item != held_key) {
    tag_state = {context.hotbar, held_key, now};
  }
  const double tag_age = now - tag_state.since;
  const float tag_alpha =
      context.reduced_motion || tag_age < kTagHoldSeconds
          ? 1.0f
          : static_cast<float>(std::max(
                0.0, 1.0 - (tag_age - kTagHoldSeconds) / kTagFadeSeconds));
  if (!held.empty() && tag_alpha > 0.0f) {
    r2d::push_tint(theme::rgb(255, 255, 255,
                              static_cast<int>(tag_alpha * 255.0f + 0.5f)));
    const char* name = display_name(held.item);
    char detail[48]{};
    bool has_detail = false;
    float detail_fraction = 1.0f;
    if (is_tool_item(held.item) && max_wear_of(held.item) > 0) {
      const auto max_wear = max_wear_of(held.item);
      const auto remaining = remaining_durability(held, max_wear);
      detail_fraction =
          static_cast<float>(remaining) / static_cast<float>(max_wear);
      text::format_to(detail, strings::Id::inventory_durability_format,
                      static_cast<unsigned>(remaining),
                      static_cast<unsigned>(max_wear));
      has_detail = true;
    }
    const float tag_w =
        std::max(font.measure_text(name),
                 has_detail ? font.measure_text(detail) : 0.0f) +
        30.0f;
    const float tag_h = (has_detail ? lh * 2.0f : lh) + 12.0f;
    const float tag_x = std::floor(cx - tag_w * 0.5f);
    const float tag_y = plate_y - 10.0f - tag_h;
    theme::rect(tag_x + 2.0f, tag_y + 3.0f, tag_w, tag_h,
                theme::rgb(0, 0, 0, 46));
    theme::notched(tag_x, tag_y, tag_w, tag_h, 2.0f,
                   theme::rgb(0, 0, 0, 160));
    theme::notched(tag_x + 1.0f, tag_y + 1.0f, tag_w - 2.0f, tag_h - 2.0f,
                   1.0f, theme::rgb(22, 24, 33, 176));
    theme::rect(tag_x + 8.0f, tag_y + 1.0f, tag_w - 16.0f, 1.0f,
                theme::with_alpha(theme::kGold, 170));
    theme::draw_label_centered(font, tag_x, tag_w, tag_y + 6.0f, name,
                               theme::kCream);
    if (has_detail) {
      theme::draw_label_centered(font, tag_x, tag_w, tag_y + 6.0f + lh,
                                 detail,
                                 theme::durability_color(detail_fraction));
    }
    r2d::pop_tint();
  }

  // F3 diagnostics. Each line is drawn on its own: draw_text has no line
  // breaks, so a single multi-line string would collapse onto one line.
  float notice_y = 10.0f;
  if (context.debug_overlay_visible) {
    char gpu_stats[64]{};
    if (!context.gpu_timing_supported) {
      text::format_to(gpu_stats, strings::Id::hud_gpu_na);
    } else if (!context.gpu_frame_valid) {
      text::format_to(gpu_stats, strings::Id::hud_gpu_pending);
    } else {
      text::format_to(gpu_stats, strings::Id::hud_gpu_format,
                      static_cast<double>(context.gpu_frame_ms),
                      static_cast<double>(context.gpu_percentiles->p95_ms));
    }

    char lines[4][176]{};
    const auto p = player.position();
    text::format_to(lines[0], strings::Id::hud_debug_position_format,
                    context.fps, static_cast<double>(p.x),
                    static_cast<double>(p.y), static_cast<double>(p.z),
                    player.grounded() ? text::get(strings::Id::hud_ground)
                                      : text::get(strings::Id::hud_air));
    text::format_to(lines[1], strings::Id::hud_debug_timings_format,
                    static_cast<double>(context.timings->total_ms),
                    static_cast<double>(context.timings->physics_ms),
                    static_cast<double>(context.timings->cpu_mesh_ms),
                    static_cast<double>(context.timings->upload_ms),
                    static_cast<double>(context.timings->draw_ms));
    text::format_to(lines[2], strings::Id::hud_debug_percentiles_format,
                    gpu_stats,
                    static_cast<double>(context.frame_percentiles->p50_ms),
                    static_cast<double>(context.frame_percentiles->p95_ms),
                    static_cast<double>(context.frame_percentiles->p99_ms));
    text::format_to(lines[3], strings::Id::hud_debug_upload_format,
                    static_cast<double>(context.timings->upload_bytes) / 1024.0,
                    context.timings->mesh_jobs, context.counters->draw_calls,
                    context.counters->triangles);

    float widest = 0.0f;
    for (const auto& line : lines) {
      widest = std::max(widest, font.measure_text(line));
    }
    const float card_w =
        std::min(std::max(0.0f, frame_width - 20.0f), widest + 44.0f);
    const float card_h = lh * 6.0f + 26.0f;
    theme::rect(12.0f, 14.0f, card_w, card_h, theme::rgb(0, 0, 0, 60));
    theme::notched(10.0f, 10.0f, card_w, card_h, 2.0f,
                   theme::rgb(0, 0, 0, 196));
    theme::notched(11.0f, 11.0f, card_w - 2.0f, card_h - 2.0f, 1.0f,
                   theme::rgb(20, 22, 30, 214));
    theme::rect(11.0f, 13.0f, 4.0f, card_h - 6.0f, theme::kMoss);
    theme::rect(11.0f, 13.0f, 2.0f, card_h - 6.0f, theme::kMossLight);
    theme::draw_label(font, 26.0f, 18.0f,
                      text::get(strings::Id::hud_diagnostics),
                      theme::kMossLight);
    theme::draw_label_right(font, 10.0f + card_w - 14.0f, 18.0f,
                            text::get(strings::Id::hud_debug_hide),
                            theme::kTextMuted);
    theme::rect(26.0f, 18.0f + lh + 2.0f, card_w - 30.0f, 1.0f,
                theme::rgb(255, 255, 255, 28));
    for (int i = 0; i < 4; ++i) {
      theme::draw_label(font, 26.0f,
                        18.0f + lh + 8.0f + lh * static_cast<float>(i),
                        lines[i], theme::kText);
    }
    notice_y = 10.0f + card_h + 8.0f;
  }

  // Positional sound captions mirror session events even when no audio
  // device is available. The queue owns the lifetime/coalescing policy.
  if (context.caption_queue != nullptr && context.caption_queue->size() > 0) {
    const float row_h = lh + 10.0f;
    const auto& queue = *context.caption_queue;
    const float total_h = static_cast<float>(queue.size()) * (row_h + 4.0f);
    const float start_y = std::max(10.0f, std::min(
        cy + 48.0f, frame_height - total_h - 126.0f));
    for (std::size_t i = 0; i < queue.size(); ++i) {
      char message[96]{};
      text::format_to(message, captions::format_id(queue[i]),
                      static_cast<double>(queue[i].distance));
      const std::string fitted = theme::ellipsize(
          font, message, std::max(80.0f, frame_width - 44.0f));
      const float w = std::min(frame_width - 20.0f,
                               font.measure_text(fitted.c_str()) + 24.0f);
      const float x = std::floor((frame_width - w) * 0.5f);
      const float y = start_y + static_cast<float>(i) * (row_h + 4.0f);
      theme::notched(x, y, w, row_h, 2.0f, theme::rgb(9, 10, 14, 210));
      theme::draw_label_centered(font, x, w, y + 5.0f, fitted.c_str(),
                                 theme::kText);
    }
  }

  // A nonfatal persistence incident, shown as a toast with a warning chip.
  if (context.recovery_notice != nullptr &&
      !context.recovery_notice->empty()) {
    const std::string text = theme::ellipsize(
        font, context.recovery_notice->c_str(),
        std::max(80.0f, frame_width - 20.0f - 64.0f));
    const float w = std::min(std::max(0.0f, frame_width - 20.0f),
                             font.measure_text(text.c_str()) + 64.0f);
    const float h = lh + 16.0f;
    theme::rect(12.0f, notice_y + 4.0f, w, h, theme::rgb(0, 0, 0, 60));
    theme::notched(10.0f, notice_y, w, h, 2.0f, theme::rgb(0, 0, 0, 200));
    theme::notched(11.0f, notice_y + 1.0f, w - 2.0f, h - 2.0f, 1.0f,
                   theme::rgb(40, 30, 18, 226));
    theme::rect(18.0f, notice_y + (h - 20.0f) * 0.5f, 20.0f, 20.0f,
                theme::kGold);
    theme::rect(19.0f, notice_y + (h - 20.0f) * 0.5f + 1.0f, 18.0f, 2.0f,
                theme::rgb(255, 240, 190));
    theme::draw_label_centered(font, 18.0f, 20.0f,
                               notice_y + (h - lh) * 0.5f, "!", theme::kInk,
                               0);
    theme::draw_label(font, 48.0f, notice_y + (h - lh) * 0.5f, text.c_str(),
                      theme::rgb(255, 226, 176));
  }
}

}  // namespace voxel::hud
