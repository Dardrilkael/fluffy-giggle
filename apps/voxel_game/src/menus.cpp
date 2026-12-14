// apps/voxel_game - menus.cpp: the modal screens' painting + click
// resolution. See menus.hpp.
//
// Every screen paints from the same rectangles it hit-tests: the entry
// menu from entry_layout(), the pause menu from menu::layout(), the
// settings sliders from settings_menu::layout(), and the inventory /
// crafting panels from InventoryPanel / CraftPanel. Nothing is positioned
// twice.
#include "menus.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <string>

#include "hud.hpp"
#include "input_mapper.hpp"
#include "item_defs.hpp"
#include "item_localization.hpp"
#include "localization.hpp"
#include "ui_theme.hpp"

namespace voxel::menu_ui {
namespace r2d = ws::ui::r2d;
namespace theme = voxel::ui_theme;

namespace {

using theme::Color;
using strings::Id;

[[nodiscard]] bool entry_hit(const UiRect& rect, float x, float y) noexcept {
  return x >= rect.x && x < rect.x + rect.w && y >= rect.y &&
         y < rect.y + rect.h;
}

// The inventory panels have always used inclusive edges; keep that.
[[nodiscard]] bool slot_hit(const UiRect& rect, float x, float y) noexcept {
  return x >= rect.x && x <= rect.x + rect.w && y >= rect.y &&
         y <= rect.y + rect.h;
}

[[nodiscard]] std::string last_played_label(std::int64_t unix_seconds) {
  if (unix_seconds <= 0) return text::get(Id::entry_never_played);
  const std::time_t timestamp = static_cast<std::time_t>(unix_seconds);
  std::tm utc{};
#if defined(_WIN32)
  if (gmtime_s(&utc, &timestamp) != 0) return text::get(Id::entry_unknown_date);
#else
  if (gmtime_r(&timestamp, &utc) == nullptr)
    return text::get(Id::entry_unknown_date);
#endif
  char label[24]{};
  if (std::strftime(label, sizeof(label), "%Y-%m-%d", &utc) == 0)
    return text::get(Id::entry_unknown_date);
  return label;
}

// A tiny landscape tile standing in for a world's thumbnail. The biome
// palette is picked from the seed so different worlds look different.
void draw_world_icon(float x, float y, float size, std::uint32_t seed) {
  struct Biome {
    Color sky;
    Color top;
    Color body;
  };
  const Biome biomes[4] = {
      {theme::rgb(112, 176, 232), theme::rgb(98, 172, 80),
       theme::rgb(128, 92, 60)},
      {theme::rgb(238, 206, 148), theme::rgb(226, 200, 128),
       theme::rgb(196, 160, 96)},
      {theme::rgb(168, 200, 234), theme::rgb(240, 244, 250),
       theme::rgb(126, 132, 146)},
      {theme::rgb(190, 122, 96), theme::rgb(164, 80, 52),
       theme::rgb(122, 58, 42)}};
  const Biome& b = biomes[theme::hash2(static_cast<int>(seed), 7) & 3u];
  theme::rect(x, y, size, size, theme::kInk);
  const float gx = x + 1.0f;
  const float gy = y + 1.0f;
  const float s = size - 2.0f;
  theme::rect(gx, gy, s, s, b.sky);
  theme::rect(gx + s * 0.68f, gy + s * 0.12f, s * 0.18f, s * 0.18f,
              theme::rgb(255, 238, 156));
  theme::rect(gx + s * 0.10f, gy + s * 0.44f, s * 0.36f, s * 0.16f,
              theme::shade(b.top, -22));
  theme::rect(gx, gy + s * 0.58f, s, s * 0.12f, b.top);
  theme::rect(gx, gy + s * 0.70f, s, s * 0.30f, b.body);
  theme::rect(gx, gy, s, 2.0f, theme::rgb(255, 255, 255, 46));
}

}  // namespace

// --- the entry menu: geometry --------------------------------------------------

EntryLayout entry_layout(float frame_width, float frame_height) {
  EntryLayout L;
  // The logo only appears when the window is tall enough for it AND the
  // panel; below that the panel gets all the height.
  const float cell = frame_height >= 700.0f ? 10.0f : 0.0f;
  const float logo_h = cell > 0.0f ? cell * 7.0f + 56.0f : 0.0f;
  const float panel_w =
      std::min(1040.0f, std::max(760.0f, frame_width - 32.0f));
  const float panel_h =
      std::min(540.0f, std::max(420.0f, frame_height - logo_h - 28.0f));
  const float top =
      std::max(8.0f, std::floor((frame_height - (logo_h + panel_h)) * 0.5f));
  L.logo_cell = cell;
  L.logo = {0.0f, top, frame_width, logo_h};
  L.panel = {std::floor((frame_width - panel_w) * 0.5f), top + logo_h,
             panel_w, panel_h};

  const float px = L.panel.x;
  const float py = L.panel.y;
  L.left_w = std::clamp(std::floor(panel_w * 0.46f), 360.0f, 480.0f);
  L.left_x = px + 24.0f;
  L.right_x = L.left_x + L.left_w + 24.0f;
  L.right_w = std::max(0.0f, px + panel_w - 24.0f - L.right_x);

  // Left column: world list, pagination, name field, world actions.
  for (std::size_t i = 0; i < L.world_rows.size(); ++i) {
    L.world_rows[i] = {L.left_x, py + 84.0f + static_cast<float>(i) * 52.0f,
                       L.left_w, 46.0f};
  }
  L.page_previous = {L.left_x, py + 346.0f, 96.0f, 26.0f};
  L.page_next = {L.left_x + L.left_w - 96.0f, py + 346.0f, 96.0f, 26.0f};
  L.page_label = {L.left_x + 100.0f, py + 346.0f, L.left_w - 200.0f, 26.0f};
  L.name_field = {L.left_x, py + 400.0f, L.left_w, 30.0f};
  const float half = std::floor((L.left_w - 8.0f) * 0.5f);
  const float other = L.left_w - 8.0f - half;
  L.world_actions = {{{L.left_x, py + 442.0f, half, 34.0f},
                      {L.left_x + half + 8.0f, py + 442.0f, other, 34.0f},
                      {L.left_x, py + 482.0f, half, 34.0f},
                      {L.left_x + half + 8.0f, py + 482.0f, other, 34.0f}}};

  // Preview mode shares the left column with the world list.
  L.tab_raw = {L.left_x, py + 58.0f, 108.0f, 26.0f};
  L.tab_rgb = {L.left_x + 114.0f, py + 58.0f, 128.0f, 26.0f};
  L.close_preview = {L.left_x + L.left_w - 104.0f, py + 58.0f, 104.0f, 26.0f};
  const float preview_size =
      std::max(64.0f, std::min(L.left_w, panel_h - 96.0f - 24.0f));
  L.preview = {L.left_x + std::floor((L.left_w - preview_size) * 0.5f),
               py + 96.0f, preview_size, preview_size};

  // Right column: seed row, map legend, the four main buttons, status.
  const float seed_y = py + 82.0f;
  const float field_w = std::max(40.0f, L.right_w - 200.0f);
  L.seed_controls[0] = {L.right_x, seed_y, 36.0f, 34.0f};
  L.seed_field = {L.right_x + 42.0f, seed_y, field_w, 34.0f};
  L.seed_controls[1] = {L.seed_field.x + field_w + 6.0f, seed_y, 36.0f, 34.0f};
  L.seed_controls[2] = {L.seed_controls[1].x + 42.0f, seed_y,
                        std::max(0.0f, L.right_x + L.right_w -
                                           (L.seed_controls[1].x + 42.0f)),
                        34.0f};
  L.legend = {L.right_x, py + 128.0f, L.right_w, 96.0f};
  L.buttons = {{{L.right_x, py + 308.0f, L.right_w, 40.0f},   // generate
                {L.right_x, py + 356.0f, L.right_w, 40.0f},   // load saved
                {L.right_x, py + 240.0f, L.right_w, 56.0f},   // play
                {L.right_x, py + 408.0f, L.right_w, 40.0f}}}; // quit
  L.status = {L.right_x, py + 474.0f, L.right_w, 42.0f};
  return L;
}

EntryAction entry_click(const EntryModel& model, float frame_width,
                        float frame_height, float mouse_x, float mouse_y) {
  EntryAction action{};
  const EntryLayout L = entry_layout(frame_width, frame_height);
  if (model.preview_loaded && entry_hit(L.tab_raw, mouse_x, mouse_y)) {
    action.kind = EntryAction::Kind::TabRaw;
    return action;
  }
  if (model.preview_loaded && entry_hit(L.tab_rgb, mouse_x, mouse_y)) {
    action.kind = EntryAction::Kind::TabRgb;
    return action;
  }
  if (model.preview_loaded && entry_hit(L.close_preview, mouse_x, mouse_y)) {
    action.kind = EntryAction::Kind::ClosePreview;
    return action;
  }

  if (!model.preview_loaded && !model.catalog_busy) {
    const std::size_t begin = static_cast<std::size_t>(
        std::max(0, model.world_page)) * kEntryWorldRows;
    for (std::size_t i = 0; i < L.world_rows.size(); ++i) {
      if (begin + i < model.worlds.size() &&
          entry_hit(L.world_rows[i], mouse_x, mouse_y)) {
        return {EntryAction::Kind::SelectWorld, model.worlds[begin + i].id};
      }
    }
    if (model.world_page > 0 &&
        entry_hit(L.page_previous, mouse_x, mouse_y)) {
      action.kind = EntryAction::Kind::WorldPrevious;
      return action;
    }
    if (begin + kEntryWorldRows < model.worlds.size() &&
        entry_hit(L.page_next, mouse_x, mouse_y)) {
      action.kind = EntryAction::Kind::WorldNext;
      return action;
    }
    if (entry_hit(L.world_actions[0], mouse_x, mouse_y)) {
      action.kind = EntryAction::Kind::CreateWorld;
      return action;
    }
    if (entry_hit(L.world_actions[1], mouse_x, mouse_y)) {
      action.kind = EntryAction::Kind::ImportLegacy;
      return action;
    }
    if (model.selected_world != 0 &&
        entry_hit(L.world_actions[2], mouse_x, mouse_y)) {
      action.kind = EntryAction::Kind::RenameWorld;
      return action;
    }
    if (model.selected_world != 0 &&
        entry_hit(L.world_actions[3], mouse_x, mouse_y)) {
      action.kind = EntryAction::Kind::DeleteWorld;
      return action;
    }
  }

  if (!model.generating && !model.catalog_busy &&
      entry_hit(L.seed_controls[0], mouse_x, mouse_y)) {
    action.kind = EntryAction::Kind::SeedDec;
    return action;
  }
  if (!model.generating && !model.catalog_busy &&
      entry_hit(L.seed_controls[1], mouse_x, mouse_y)) {
    action.kind = EntryAction::Kind::SeedInc;
    return action;
  }
  if (!model.generating && !model.catalog_busy &&
      entry_hit(L.seed_controls[2], mouse_x, mouse_y)) {
    action.kind = EntryAction::Kind::SeedRandom;
    return action;
  }

  if (entry_hit(L.buttons[0], mouse_x, mouse_y)) {
    action.kind = EntryAction::Kind::Generate;
  } else if (!model.generating && entry_hit(L.buttons[1], mouse_x, mouse_y)) {
    action.kind = EntryAction::Kind::LoadSaved;
  } else if (!model.generating && !model.catalog_busy &&
             model.selected_world != 0 &&
             entry_hit(L.buttons[2], mouse_x, mouse_y)) {
    action.kind = EntryAction::Kind::Play;
  } else if (!model.generating && !model.catalog_busy &&
             entry_hit(L.buttons[3], mouse_x, mouse_y)) {
    action.kind = EntryAction::Kind::Quit;
  }
  return action;
}

// --- the entry menu: painting -----------------------------------------------------

namespace {

// Stepped terrain + sky, drawn from deterministic block cells so the title
// screen is recognisably a voxel game without loading a world.
void draw_tree(float x, float ground_y) {
  const Color bark = theme::rgb(106, 76, 48);
  theme::rect(x + 24.0f, ground_y - 96.0f, 24.0f, 96.0f, bark);
  theme::rect(x + 24.0f, ground_y - 96.0f, 6.0f, 96.0f,
              theme::shade(bark, 22));
  theme::rect(x + 42.0f, ground_y - 96.0f, 6.0f, 96.0f,
              theme::shade(bark, -26));
  const Color leaf_dark = theme::rgb(44, 106, 52);
  const Color leaf = theme::rgb(62, 134, 64);
  theme::rect(x - 24.0f, ground_y - 144.0f, 120.0f, 48.0f, leaf_dark);
  theme::rect(x, ground_y - 192.0f, 72.0f, 48.0f, leaf);
  theme::rect(x - 24.0f, ground_y - 144.0f, 120.0f, 4.0f,
              theme::shade(leaf_dark, 20));
  theme::rect(x, ground_y - 192.0f, 72.0f, 4.0f, theme::shade(leaf, 26));
  for (int i = 0; i < 7; ++i) {
    const std::uint32_t h = theme::hash2(static_cast<int>(x) + i, 91);
    const float sx = x - 18.0f + static_cast<float>(h % 108u);
    const float sy = ground_y - 186.0f + static_cast<float>((h >> 8) % 84u);
    theme::rect(sx, sy, 6.0f, 6.0f,
                theme::shade(leaf, (h & 16u) != 0u ? 22 : -24));
  }
}

}  // namespace

void draw_entry_background(bool preview_loaded, float frame_width,
                           float frame_height) {
  const float horizon = std::floor(frame_height * 0.66f / 24.0f) * 24.0f;

  // Sky: stepped bands from deep blue to a pale horizon.
  theme::vgradient(0.0f, 0.0f, frame_width, horizon + 48.0f,
                   theme::rgb(58, 112, 192), theme::rgb(190, 222, 246),
                   16.0f);

  // Sun with a squared glow.
  const float sun = 56.0f;
  const float sun_x = std::floor(frame_width * 0.80f);
  const float sun_y = std::floor(frame_height * 0.15f);
  const int glow_alpha = 14 + static_cast<int>(12.0f * theme::pulse(0.2f));
  for (int i = 3; i >= 1; --i) {
    const float g = static_cast<float>(i) * 16.0f;
    theme::rect(sun_x - g, sun_y - g, sun + g * 2.0f, sun + g * 2.0f,
                theme::rgb(255, 246, 200, glow_alpha));
  }
  theme::rect(sun_x, sun_y, sun, sun, theme::rgb(255, 244, 190));
  theme::rect(sun_x + 8.0f, sun_y + 8.0f, sun - 16.0f, sun - 16.0f,
              theme::rgb(255, 252, 232));

  // Blocky clouds.
  struct Cloud {
    float fx;
    float fy;
    float w;
    float h;
  };
  const Cloud clouds[5] = {{0.10f, 0.13f, 168.0f, 36.0f},
                           {0.38f, 0.07f, 240.0f, 42.0f},
                           {0.62f, 0.26f, 144.0f, 30.0f},
                           {0.90f, 0.35f, 192.0f, 36.0f},
                           {0.24f, 0.30f, 120.0f, 24.0f}};
  const double clock = theme::animation_seconds();
  const double cloud_span = static_cast<double>(frame_width) + 480.0;
  int cloud_index = 0;
  for (const Cloud& c : clouds) {
    // Each cloud drifts right at its own speed and wraps past the edge.
    const double speed = 5.0 + 3.0 * static_cast<double>(cloud_index++);
    const double travelled =
        std::fmod(static_cast<double>(frame_width * c.fx) + 240.0 +
                      clock * speed,
                  cloud_span);
    const float cx = std::floor(static_cast<float>(travelled) - 240.0f);
    const float cy = std::floor(frame_height * c.fy / 6.0f) * 6.0f;
    theme::rect(cx + c.w * 0.18f, cy - c.h * 0.55f, c.w * 0.40f, c.h * 0.55f,
                theme::rgb(255, 255, 255, 232));
    theme::rect(cx + c.w * 0.58f, cy - c.h * 0.32f, c.w * 0.24f, c.h * 0.32f,
                theme::rgb(255, 255, 255, 232));
    theme::rect(cx, cy, c.w, c.h, theme::rgb(255, 255, 255, 236));
    theme::rect(cx, cy + c.h - 6.0f, c.w, 6.0f, theme::rgb(204, 220, 242, 236));
  }

  // Two ranges of stepped mountains.
  const int columns = static_cast<int>(std::ceil(frame_width / 24.0f)) + 1;
  for (int layer = 0; layer < 2; ++layer) {
    const Color body = layer == 0 ? theme::rgb(124, 154, 200)
                                  : theme::rgb(84, 128, 156);
    for (int i = 0; i < columns; ++i) {
      const float fi = static_cast<float>(i);
      const float wave =
          layer == 0
              ? 130.0f + 64.0f * std::sin(fi * 0.17f + 0.6f) +
                    32.0f * std::sin(fi * 0.41f + 2.0f)
              : 84.0f + 40.0f * std::sin(fi * 0.23f + 1.7f) +
                    20.0f * std::sin(fi * 0.57f);
      const float h = std::max(24.0f, std::floor(wave / 24.0f) * 24.0f);
      const float x = fi * 24.0f;
      theme::rect(x, horizon - h, 24.0f, h + 8.0f, body);
      theme::rect(x, horizon - h, 24.0f, 4.0f, theme::shade(body, 26));
      if (layer == 0 && h >= 168.0f) {  // snow on the tall peaks
        const float cap = h >= 216.0f ? 48.0f : 24.0f;
        theme::rect(x, horizon - h, 24.0f, cap, theme::rgb(238, 244, 252));
        theme::rect(x, horizon - h + cap - 6.0f, 24.0f, 6.0f,
                    theme::rgb(190, 206, 230));
        theme::rect(x, horizon - h, 24.0f, 4.0f, theme::rgb(255, 255, 255));
      }
    }
  }
  // Atmospheric haze where the ranges meet the ground.
  theme::vgradient(0.0f, horizon - 72.0f, frame_width, 80.0f,
                   theme::rgb(214, 232, 250, 0), theme::rgb(214, 232, 250, 96),
                   6.0f);

  // Ground: grass-topped columns of 48-px dirt and stone blocks.
  constexpr float block = 48.0f;
  const int ground_cols = static_cast<int>(std::ceil(frame_width / block));
  const auto surface = [&](int col) {
    const int step = static_cast<int>(theme::hash2(col, 3) % 3u) - 1;
    return horizon + static_cast<float>(step) * 24.0f;
  };
  for (int col = 0; col < ground_cols; ++col) {
    const float x = static_cast<float>(col) * block;
    const float top = surface(col);
    int row = 0;
    for (float y = top; y < frame_height; y += block, ++row) {
      const std::uint32_t h = theme::hash2(col, row + 11);
      const int jitter = static_cast<int>(h % 3u) * 5 - 5;
      Color base{};
      if (row == 0) {
        base = theme::rgb(94 + jitter, 150 + jitter, 70 + jitter);
      } else if (row < 3) {
        base = theme::rgb(132 + jitter, 94 + jitter, 62 + jitter);
      } else {
        base = theme::rgb(118 + jitter, 121 + jitter, 130 + jitter);
      }
      theme::rect(x, y, block, block, base);
      if (row == 0) {
        theme::rect(x, y, block, 12.0f, theme::rgb(116, 190, 88));
        theme::rect(x, y + 12.0f, block, 3.0f, theme::rgb(70, 112, 50));
        if ((h & 3u) == 0u) {  // a tuft of tall grass on the surface
          const float gx = x + 6.0f + static_cast<float>((h >> 4) % 30u);
          theme::rect(gx, y - 9.0f, 3.0f, 9.0f, theme::rgb(96, 168, 72));
          theme::rect(gx + 4.0f, y - 6.0f, 3.0f, 6.0f,
                      theme::rgb(124, 196, 92));
          theme::rect(gx - 4.0f, y - 5.0f, 3.0f, 5.0f,
                      theme::rgb(84, 148, 64));
        } else if ((h & 15u) == 5u) {  // a flower
          static constexpr Color petals[4] = {
              theme::rgb(236, 84, 92), theme::rgb(250, 214, 80),
              theme::rgb(238, 240, 248), theme::rgb(150, 110, 230)};
          const float fx = x + 10.0f + static_cast<float>((h >> 5) % 24u);
          theme::rect(fx + 2.0f, y - 8.0f, 2.0f, 8.0f,
                      theme::rgb(70, 130, 56));
          theme::rect(fx - 1.0f, y - 14.0f, 8.0f, 6.0f,
                      petals[(h >> 9) & 3u]);
          theme::rect(fx + 1.0f, y - 12.0f, 4.0f, 2.0f,
                      theme::rgb(255, 238, 150));
        }
      }
      theme::rect(x, y, block, 2.0f, theme::rgb(255, 255, 255, 22));
      theme::rect(x, y, 2.0f, block, theme::rgb(0, 0, 0, 38));
      if (row >= 3 && (h & 7u) == 0u) {  // an ore speck
        const bool coal = (h & 8u) != 0u;
        theme::rect(x + 12.0f + static_cast<float>((h >> 4) % 18u),
                    y + 12.0f + static_cast<float>((h >> 9) % 18u), 9.0f, 9.0f,
                    coal ? theme::rgb(38, 38, 44) : theme::rgb(214, 170, 132));
      } else if ((h & 3u) == 1u) {  // a texture speck
        theme::rect(x + 8.0f + static_cast<float>((h >> 4) % 28u),
                    y + 14.0f + static_cast<float>((h >> 9) % 24u), 6.0f, 6.0f,
                    theme::shade(base, (h & 64u) != 0u ? 14 : -16));
      }
    }
  }

  // Trees at the edges, clear of the centred panel.
  draw_tree(block * 0.5f, surface(0) + 4.0f);
  const int last = std::max(2, ground_cols - 3);
  draw_tree(static_cast<float>(last) * block, surface(last) + 4.0f);

  // Vignette so panels and the logo read against the scenery.
  theme::vgradient(0.0f, 0.0f, frame_width, 180.0f, theme::rgb(0, 0, 0, 70),
                   theme::rgb(0, 0, 0, 0), 12.0f);
  theme::vgradient(0.0f, frame_height - 220.0f, frame_width, 220.0f,
                   theme::rgb(0, 0, 0, 0), theme::rgb(0, 0, 0, 120), 12.0f);
  if (preview_loaded) {
    theme::rect(0.0f, 0.0f, frame_width, frame_height,
                theme::rgb(6, 10, 18, 96));
  }
}

void draw_entry(const EntryModel& model, const r2d::Font& font,
                const r2d::Texture& preview_texture, float frame_width,
                float frame_height, float mouse_x, float mouse_y) {
  if (font.empty()) return;
  const EntryLayout L = entry_layout(frame_width, frame_height);
  const UiRect& panel = L.panel;
  const float lh = font.line_height();
  const auto button = [&](const UiRect& r, const char* label,
                          theme::ButtonTone tone, bool disabled) {
    theme::draw_button(font, r.x, r.y, r.w, r.h, label, tone,
                       !disabled && entry_hit(r, mouse_x, mouse_y), disabled);
  };

  // Logo: stone block letters over a gold subtitle.
  if (L.logo_cell > 0.0f) {
    theme::draw_logo(frame_width * 0.5f, L.logo.y + 6.0f, L.logo_cell,
                     "VOXEL");
    const char* subtitle = text::get(Id::entry_worlds);
    const float sub_w = theme::block_text_width(subtitle, 3.0f);
    theme::draw_block_text(
        std::floor(frame_width * 0.5f - sub_w * 0.5f),
        L.logo.y + 6.0f + L.logo_cell * 7.0f + 16.0f, 3.0f, subtitle,
        theme::kGold, theme::rgb(0, 0, 0, 190), 3.0f);
  }

  theme::draw_frame(panel.x, panel.y, panel.w, panel.h);
  theme::draw_panel_header(font, panel.x, panel.y, panel.w,
                           text::get(Id::entry_select_world));
  theme::draw_label_right(font, panel.x + panel.w - 24.0f,
                          panel.y + 6.0f + (44.0f - lh) * 0.5f,
                          text::get(Id::entry_tagline), theme::kTextMuted);

  // --- left column: world list or the optional PNG preview ------------------
  if (model.preview_loaded) {
    button(L.tab_raw, text::get(Id::entry_raw_rgba),
           model.combined_rgb ? theme::ButtonTone::quiet
                              : theme::ButtonTone::primary,
           false);
    button(L.tab_rgb, text::get(Id::entry_combined_rgb),
           model.combined_rgb ? theme::ButtonTone::primary
                              : theme::ButtonTone::quiet,
           false);
    button(L.close_preview, text::get(Id::entry_world_list),
           theme::ButtonTone::secondary, false);
    theme::draw_inset(L.preview.x - 4.0f, L.preview.y - 4.0f,
                      L.preview.w + 8.0f, L.preview.h + 8.0f);
    if (preview_texture.id != 0) {
      r2d::draw_quad(L.preview.x, L.preview.y, L.preview.w, L.preview.h,
                     r2d::rgba(255, 255, 255, 255), preview_texture);
    }
  } else {
    theme::draw_section_label(font, L.left_x, panel.y + 58.0f, L.left_w,
                              text::get(Id::entry_world_saves));
    const std::size_t begin = static_cast<std::size_t>(
        std::max(0, model.world_page)) * kEntryWorldRows;
    for (std::size_t i = 0; i < L.world_rows.size(); ++i) {
      const UiRect& row = L.world_rows[i];
      if (begin + i >= model.worlds.size()) {
        theme::draw_inset(row.x, row.y, row.w, row.h,
                          theme::rgb(23, 25, 33));
        continue;
      }
      const EntryWorld& world = model.worlds[begin + i];
      const bool selected = world.id == model.selected_world;
      const bool hovered = !model.catalog_busy &&
                           entry_hit(row, mouse_x, mouse_y);
      const Color fill = selected  ? theme::rgb(28, 46, 34)
                         : hovered ? theme::rgb(38, 43, 57)
                                   : theme::kSlate900;
      theme::draw_inset(row.x, row.y, row.w, row.h, fill);
      if (selected) {
        theme::rect(row.x + 1.0f, row.y + 1.0f, 4.0f, row.h - 2.0f,
                    theme::kMoss);
        theme::rect(row.x + 1.0f, row.y + 1.0f, row.w - 2.0f, 1.0f,
                    theme::with_alpha(theme::kMossLight, 150));
        theme::rect(row.x + 1.0f, row.y + row.h - 2.0f, row.w - 2.0f, 1.0f,
                    theme::with_alpha(theme::kMoss, 170));
      } else if (hovered) {
        theme::rect(row.x + 1.0f, row.y + 1.0f, 4.0f, row.h - 2.0f,
                    theme::kStoneMid);
      }
      draw_world_icon(row.x + 12.0f, row.y + 6.0f, 34.0f, world.seed);
      const float text_x = row.x + 58.0f;
      const float text_w = row.w - 58.0f - 12.0f;
      const std::string name =
          theme::ellipsize(font, world.name.c_str(), text_w);
      theme::draw_label(font, text_x, row.y + 3.0f, name.c_str(),
                        selected ? theme::kCream : theme::kText);
      char details[96]{};
      const std::string played = last_played_label(
          world.last_played_unix_seconds);
      text::format_to(details, Id::entry_world_details_format,
                      world.seed, played.c_str());
      const std::string details_fit =
          theme::ellipsize(font, details, text_w);
      theme::draw_label(font, text_x, row.y + 3.0f + lh - 1.0f,
                        details_fit.c_str(), theme::kTextMuted);
    }
    if (model.worlds.empty()) {
      const UiRect& first = L.world_rows[0];
      theme::draw_inset(first.x, first.y, L.left_w, 104.0f);
      draw_world_icon(first.x + 16.0f, first.y + 22.0f, 60.0f, model.seed);
      theme::draw_label(font, first.x + 92.0f, first.y + 22.0f,
                        text::get(Id::entry_empty_title), theme::kGold);
      const std::string hint = theme::ellipsize(
          font, text::get(Id::entry_empty_body), L.left_w - 92.0f - 12.0f);
      theme::draw_label(font, first.x + 92.0f, first.y + 22.0f + lh + 2.0f,
                        hint.c_str(), theme::kTextDim);
    }
    button(L.page_previous, text::get(Id::entry_previous),
           theme::ButtonTone::quiet, model.world_page <= 0);
    button(L.page_next, text::get(Id::entry_next), theme::ButtonTone::quiet,
           begin + kEntryWorldRows >= model.worlds.size());
    char page[48]{};
    text::format_to(page, Id::entry_page_format, model.world_page + 1,
                    std::max(1, static_cast<int>(
                                    (model.worlds.size() + kEntryWorldRows - 1) /
                                    kEntryWorldRows)));
    theme::draw_label_centered(font, L.page_label.x, L.page_label.w,
                               L.page_label.y + (L.page_label.h - lh) * 0.5f,
                               page, theme::kTextMuted);

    theme::draw_section_label(font, L.left_x, panel.y + 376.0f, L.left_w,
                              text::get(Id::entry_name_label));
    const UiRect& field = L.name_field;
    theme::draw_inset(field.x, field.y, field.w, field.h);
    const float avail = field.w - 24.0f;
    const float name_w = font.measure_text(model.world_name.c_str());
    r2d::push_clip(field.x + 4.0f, field.y + 2.0f, field.w - 8.0f,
                   field.h - 4.0f);
    if (model.world_name.empty()) {
      theme::draw_label(font, field.x + 12.0f,
                        theme::centered_text_y(font, field.y, field.h),
                        text::get(Id::entry_name_placeholder),
                        theme::kTextMuted, 0);
    } else {
      theme::draw_label(font,
                        field.x + 12.0f + (name_w > avail ? avail - name_w : 0.0f),
                        theme::centered_text_y(font, field.y, field.h),
                        model.world_name.c_str(), theme::kText);
    }
    r2d::pop_clip();
    theme::rect(field.x + 12.0f + std::min(name_w, avail) + 3.0f,
                field.y + 6.0f, 2.0f, field.h - 12.0f,
                theme::with_alpha(theme::kGold, 210));

    const char* labels[4] = {text::get(Id::entry_create_world),
                             text::get(Id::entry_import_legacy),
                             text::get(Id::entry_rename_world),
                             text::get(Id::entry_delete_world)};
    constexpr theme::ButtonTone tones[4] = {
        theme::ButtonTone::primary, theme::ButtonTone::secondary,
        theme::ButtonTone::quiet, theme::ButtonTone::danger};
    for (std::size_t i = 0; i < L.world_actions.size(); ++i) {
      const bool disabled = model.catalog_busy ||
                            (i >= 2 && model.selected_world == 0);
      button(L.world_actions[i], labels[i], tones[i], disabled);
    }
  }

  // --- right column: seed, map legend, main actions ---------------------------
  theme::draw_section_label(font, L.right_x, panel.y + 58.0f, L.right_w,
                            text::get(Id::entry_seed_label));
  const bool seed_locked = model.generating || model.catalog_busy;
  button(L.seed_controls[0], "-", theme::ButtonTone::quiet, seed_locked);
  button(L.seed_controls[1], "+", theme::ButtonTone::quiet, seed_locked);
  button(L.seed_controls[2], text::get(Id::entry_randomize),
         theme::ButtonTone::quiet, seed_locked);
  theme::draw_inset(L.seed_field.x, L.seed_field.y, L.seed_field.w,
                    L.seed_field.h);
  char seed_text[48]{};
  std::snprintf(seed_text, sizeof(seed_text), "%u", model.seed);
  theme::draw_label_centered(
      font, L.seed_field.x, L.seed_field.w,
      theme::centered_text_y(font, L.seed_field.y, L.seed_field.h), seed_text,
      theme::kGold);

  theme::draw_inset(L.legend.x, L.legend.y, L.legend.w, L.legend.h,
                    theme::rgb(24, 27, 36));
  const float lx = L.legend.x + 14.0f;
  const float lw = L.legend.w - 28.0f;
  float ly = L.legend.y + 8.0f;
  const auto legend_line = [&](const char* text, Color color) {
    const std::string fit = theme::ellipsize(font, text, lw);
    theme::draw_label(font, lx, ly, fit.c_str(), color);
    ly += lh;
  };
  if (model.combined_rgb) {
    legend_line(text::get(Id::entry_combined_rgb), theme::kGold);
    ly += 3.0f;
    legend_line(text::get(Id::entry_rgb_explain_1), theme::kTextDim);
    legend_line(text::get(Id::entry_rgb_explain_2), theme::kTextDim);
    legend_line(text::get(Id::entry_rgb_explain_3), theme::kTextDim);
  } else {
    legend_line(text::get(Id::entry_raw_rgba), theme::kGold);
    ly += 3.0f;
    legend_line(text::get(Id::entry_raw_explain_1), theme::kTextDim);
    legend_line(text::get(Id::entry_raw_explain_2), theme::kTextDim);
  }

  const char* main_labels[4] = {
      model.generating ? text::get(Id::entry_generating)
                       : text::get(Id::entry_generate_preview),
      text::get(Id::entry_open_saved_preview),
      text::get(Id::entry_play_world), text::get(Id::entry_quit_game)};
  constexpr theme::ButtonTone main_tones[4] = {
      theme::ButtonTone::secondary, theme::ButtonTone::quiet,
      theme::ButtonTone::primary, theme::ButtonTone::danger};
  for (std::size_t i = 0; i < L.buttons.size(); ++i) {
    const bool disabled = (model.generating && i != 0u) ||
                          (i == 1u && !model.saved_available) ||
                          (i == 2u && (model.catalog_busy ||
                                       model.selected_world == 0)) ||
                          (i == 3u && model.catalog_busy);
    button(L.buttons[i], main_labels[i], main_tones[i], disabled);
  }

  theme::draw_inset(L.status.x, L.status.y, L.status.w, L.status.h,
                    theme::rgb(22, 24, 32));
  theme::rect(L.status.x + 12.0f, L.status.y + (L.status.h - 8.0f) * 0.5f,
              8.0f, 8.0f,
              model.generating
                  ? theme::mix(theme::kGoldDeep, theme::kCream,
                               theme::pulse(2.0f))
                  : theme::kMoss);
  if (model.status != nullptr && !model.status->empty()) {
    const std::string fit = theme::ellipsize(
        font, model.status->c_str(), std::max(0.0f, L.status.w - 40.0f));
    theme::draw_label(font, L.status.x + 30.0f,
                      theme::centered_text_y(font, L.status.y, L.status.h),
                      fit.c_str(), theme::kText);
  }
}

// --- the pause menu --------------------------------------------------------------------

void draw_pause(float frame_width, float frame_height, float mouse_x,
                float mouse_y, const r2d::Font& font) {
  if (font.empty()) return;
  theme::draw_scrim(frame_width, frame_height);

  // The buttons come from the shared layout (hit-tested against the same
  // rects); the panel is sized around them.
  const auto buttons = menu::layout(frame_width, frame_height);
  const float panel_x = std::floor(buttons[0].x - 48.0f);
  const float panel_y = std::floor(buttons[0].y - 112.0f);
  const float panel_w = buttons[0].w + 96.0f;
  const float panel_h =
      (buttons[1].y + buttons[1].h) - panel_y + 74.0f;
  theme::draw_frame(panel_x, panel_y, panel_w, panel_h);

  const char* title = text::get(Id::pause_title);
  const float title_scale = 4.0f;
  const float title_w = theme::block_text_width(title, title_scale);
  theme::draw_block_text(std::floor(panel_x + (panel_w - title_w) * 0.5f),
                         panel_y + 24.0f, title_scale, title, theme::kGold,
                         theme::rgb(0, 0, 0, 160), 3.0f);
  theme::draw_label_centered(font, panel_x, panel_w, panel_y + 62.0f,
                             text::get(Id::pause_world_waiting),
                             theme::kTextDim);
  theme::rect(panel_x + 24.0f, panel_y + 92.0f, panel_w - 48.0f, 1.0f,
              theme::kInk);
  theme::rect(panel_x + 24.0f, panel_y + 93.0f, panel_w - 48.0f, 1.0f,
              theme::rgb(255, 255, 255, 24));

  const char* labels[menu::kButtonCount] = {
      text::get(Id::pause_resume), text::get(Id::pause_quit)};
  for (int i = 0; i < menu::kButtonCount; ++i) {
    const menu::Button& b = buttons[static_cast<std::size_t>(i)];
    theme::draw_button(font, b.x, b.y, b.w, b.h, labels[i],
                       i == 0 ? theme::ButtonTone::primary
                              : theme::ButtonTone::danger,
                       menu::hit(b, mouse_x, mouse_y), false);
  }

  // A reminder of the other panels, as keycaps.
  const float foot_y = buttons[1].y + buttons[1].h;
  theme::rect(panel_x + 24.0f, foot_y + 20.0f, panel_w - 48.0f, 1.0f,
              theme::kInk);
  theme::rect(panel_x + 24.0f, foot_y + 21.0f, panel_w - 48.0f, 1.0f,
              theme::rgb(255, 255, 255, 24));
  struct Hint {
    const char* key;
    const char* label;
  };
  const Hint hints[3] = {{"P", text::get(Id::pause_settings)},
                         {"E", text::get(Id::pause_inventory)},
                         {"C", text::get(Id::pause_crafting)}};
  constexpr float gap = 12.0f;
  float total = gap * 2.0f;
  for (const Hint& h : hints) total += theme::hint_width(font, h.key, h.label);
  float hx = std::floor(panel_x + (panel_w - total) * 0.5f);
  for (const Hint& h : hints) {
    hx += theme::draw_hint(font, hx, foot_y + 32.0f, h.key, h.label) + gap;
  }
}

// --- the settings panel ---------------------------------------------------------------

SettingsClick settings_click(float frame_width, float frame_height,
                             float mouse_x, float mouse_y, int scroll) {
  if (ws::ui::layout::hit(
          settings_menu::scroll_up_control(frame_width, frame_height),
          mouse_x, mouse_y)) {
    return {-1, 0.0f, false, -1, -1, false};
  }
  if (ws::ui::layout::hit(
          settings_menu::scroll_down_control(frame_width, frame_height),
          mouse_x, mouse_y)) {
    return {-1, 0.0f, false, -1, 1, false};
  }
  const int control = settings_menu::selected_control(
      frame_width, frame_height, mouse_x, mouse_y, scroll);
  if (control < 0) return {};
  if (control < settings_menu::kSliderCount) {
    settings_menu::Slider slider{settings_menu::control_bounds(
        frame_width, frame_height, control, scroll)};
    constexpr float min_values[] = {0.0005f, 60.0f, 32.0f};
    constexpr float max_values[] = {0.0060f, 110.0f, 256.0f};
    slider.minimum = min_values[control];
    slider.maximum = max_values[control];
    slider.index = control;
    return {control, settings_menu::value_from_x(slider, mouse_x), false,
            control, 0, false};
  }
  return {-1, 0.0f, control == settings_menu::language, control, 0, true};
}

namespace {

void draw_focus(const UiRect& bounds) {
  theme::rect(bounds.x - 2.0f, bounds.y - 2.0f, bounds.w + 4.0f, 2.0f,
              theme::kGold);
  theme::rect(bounds.x - 2.0f, bounds.y + bounds.h, bounds.w + 4.0f, 2.0f,
              theme::kGold);
  theme::rect(bounds.x - 2.0f, bounds.y, 2.0f, bounds.h, theme::kGold);
  theme::rect(bounds.x + bounds.w, bounds.y, 2.0f, bounds.h, theme::kGold);
}

[[nodiscard]] const char* setting_label(int control) {
  using namespace settings_menu;
  switch (control) {
    case mouse_sensitivity: return text::get(Id::settings_mouse_sensitivity);
    case field_of_view: return text::get(Id::settings_field_of_view);
    case render_distance: return text::get(Id::settings_render_distance);
    case language: return text::get(Id::settings_language);
    case ui_scale: return text::get(Id::settings_ui_scale);
    case color_palette: return text::get(Id::settings_color_palette);
    case settings_menu::captions: return text::get(Id::settings_captions);
    case reduced_motion: return text::get(Id::settings_reduced_motion);
    case toggle_mining: return text::get(Id::settings_toggle_mining);
    case toggle_sprint: return text::get(Id::settings_toggle_sprint);
    default: return "";
  }
}

template <std::size_t N>
void format_setting_value(int control, const SettingsValues& values,
                          char (&output)[N]) {
  using namespace settings_menu;
  const auto boolean = [&](bool value) {
    std::snprintf(output, N, "%s",
                  text::get(value ? Id::common_on : Id::common_off));
  };
  switch (control) {
    case mouse_sensitivity:
      std::snprintf(output, N, "%.4f",
                    static_cast<double>(values.mouse_sensitivity));
      break;
    case field_of_view:
      text::format_to(output, Id::settings_degrees_format,
                      static_cast<double>(values.fov_degrees));
      break;
    case render_distance:
      text::format_to(output, Id::settings_blocks_format,
                      static_cast<double>(values.render_distance));
      break;
    case language:
      std::snprintf(output, N, "%s", text::get(
          values.language == Language::portuguese_brazil
              ? Id::language_portuguese_brazil : Id::language_english));
      break;
    case ui_scale:
      std::snprintf(output, N, "%.0f %%",
                    static_cast<double>(values.ui_scale * 100.0f));
      break;
    case color_palette:
      std::snprintf(output, N, "%s", text::get(
          values.color_palette == ColorPalette::colorblind_safe
              ? Id::palette_colorblind_safe : Id::palette_standard));
      break;
    case settings_menu::captions: boolean(values.captions); break;
    case reduced_motion: boolean(values.reduced_motion); break;
    case toggle_mining: boolean(values.toggle_mining); break;
    case toggle_sprint: boolean(values.toggle_sprint); break;
    default:
      output[0] = '\0';
      break;
  }
}

}  // namespace

void draw_settings(const SettingsValues& values, float frame_width,
                   float frame_height, const r2d::Font& font, float mouse_x,
                   float mouse_y, int scroll, int focus) {
  if (font.empty()) return;
  const float lh = font.line_height();
  const UiRect panel = settings_menu::panel(frame_width, frame_height);
  scroll = std::clamp(scroll, 0, settings_menu::max_scroll(frame_height));
  theme::draw_scrim(frame_width, frame_height);
  theme::draw_frame(panel.x, panel.y, panel.w, panel.h);
  theme::draw_panel_header(font, panel.x, panel.y, panel.w,
                           text::get(Id::settings_title));
  theme::draw_hint(
      font, panel.x + panel.w - 24.0f -
                theme::hint_width(font, "ESC", text::get(Id::common_close)),
      panel.y + 17.0f, "ESC", text::get(Id::common_close));

  const float slider_values[] = {values.mouse_sensitivity, values.fov_degrees,
                                 values.render_distance};
  const SettingsValues defaults{};
  const float default_values[] = {defaults.mouse_sensitivity,
                                  defaults.fov_degrees,
                                  defaults.render_distance};
  constexpr float min_values[] = {0.0005f, 60.0f, 32.0f};
  constexpr float max_values[] = {0.0060f, 110.0f, 256.0f};
  const int hovered = settings_menu::selected_control(
      frame_width, frame_height, mouse_x, mouse_y, scroll);
  for (int i = 0; i < settings_menu::kControlCount; ++i) {
    if (!settings_menu::control_visible(frame_height, i, scroll)) continue;
    const UiRect bounds = settings_menu::control_bounds(
        frame_width, frame_height, i, scroll);
    const bool active = hovered == i;
    char formatted[64]{};
    format_setting_value(i, values, formatted);
    if (i < settings_menu::kSliderCount) {
      const UiRect card{panel.x + 24.0f, bounds.y - 44.0f, panel.w - 48.0f,
                        66.0f};
      theme::draw_inset(card.x, card.y, card.w, card.h,
                        active ? theme::rgb(30, 34, 45) : theme::kSlate900);
      theme::draw_label(font, bounds.x, bounds.y - 38.0f, setting_label(i),
                        active ? theme::kCream : theme::kText);
      theme::draw_label_right(font, bounds.x + bounds.w, bounds.y - 38.0f,
                              formatted, active ? theme::kCream : theme::kGold);
      const float t = std::clamp((slider_values[i] - min_values[i]) /
                                     (max_values[i] - min_values[i]),
                                 0.0f, 1.0f);
      // A tick under the track marks the shipped default.
      const float default_t = std::clamp(
          (default_values[i] - min_values[i]) / (max_values[i] - min_values[i]),
          0.0f, 1.0f);
      theme::rect(std::floor(bounds.x + bounds.w * default_t),
                  bounds.y + bounds.h + 3.0f, 2.0f, 3.0f,
                  theme::with_alpha(theme::kGold, 150));
      theme::draw_slider(bounds.x, bounds.y, bounds.w, bounds.h, t, active);
      if (focus == i) draw_focus(card);
    } else {
      theme::draw_inset(bounds.x, bounds.y, bounds.w, bounds.h,
                        active ? theme::rgb(30, 34, 45) : theme::kSlate900);
      const float text_y = theme::centered_text_y(font, bounds.y, bounds.h);
      theme::draw_label(font, bounds.x + 12.0f, text_y, setting_label(i),
                        active ? theme::kCream : theme::kText);
      theme::draw_label_right(font, bounds.x + bounds.w - 12.0f, text_y,
                              formatted, theme::kGold);
      if (focus == i) draw_focus(bounds);
    }
  }
  const auto up = settings_menu::scroll_up_control(frame_width, frame_height);
  const auto down = settings_menu::scroll_down_control(frame_width, frame_height);
  theme::draw_button(font, up.x, up.y, up.w, up.h, "^",
                     theme::ButtonTone::quiet, false, scroll == 0);
  theme::draw_button(font, down.x, down.y, down.w, down.h, "v",
                     theme::ButtonTone::quiet, false,
                     scroll == settings_menu::max_scroll(frame_height));

  const float foot_y = panel.y + panel.h - 14.0f - lh;
  const std::string footer = theme::ellipsize(
      font, text::get(Id::settings_slider_hint), panel.w - 56.0f);
  theme::draw_label(font, panel.x + 28.0f, foot_y, footer.c_str(),
                    theme::kTextMuted);
}

// --- the inventory + crafting panels ---------------------------------------------

InventoryAction inventory_click(bool inventory_view, float frame_width,
                                float frame_height, float mouse_x,
                                float mouse_y) {
  if (inventory_view) {
    for (int visual = 0; visual < static_cast<int>(kInventorySize);
         ++visual) {
      const UiRect slot =
          InventoryPanel::slot_rect(frame_width, frame_height, visual);
      if (!slot_hit(slot, mouse_x, mouse_y)) continue;
      const int slot_index = InventoryPanel::backing_index(visual);
      if (slot_index < hotbar::kSlots) {
        return {InventoryAction::Kind::SelectHotbar, slot_index};
      }
      return {InventoryAction::Kind::SwapSlot, slot_index};
    }
  } else {
    const float x = (frame_width - CraftPanel::kWidth) * 0.5f;
    const float y = (frame_height - CraftPanel::kHeight) * 0.5f;
    for (std::size_t i = 0; i < kRecipes.size(); ++i) {
      const UiRect row{x + CraftPanel::row_x(i), y + CraftPanel::row_y(i),
                       CraftPanel::kRowW, CraftPanel::kRowH};
      if (slot_hit(row, mouse_x, mouse_y)) {
        return {InventoryAction::Kind::Craft, static_cast<int>(i)};
      }
    }
  }
  return {};
}

namespace {

void draw_inventory_view(const Inventory& inventory, int hotbar_index,
                         const r2d::Font& font,
                         const std::array<r2d::Texture, atlas::kTileCount>&
                             tiles,
                         float frame_width, float frame_height, float mouse_x,
                         float mouse_y) {
  const float lh = font.line_height();
  const UiRect p = InventoryPanel::panel(frame_width, frame_height);
  theme::draw_frame(p.x, p.y, p.w, p.h);
  theme::draw_panel_header(font, p.x, p.y, p.w, text::get(Id::inventory_title));
  theme::draw_hint(
      font, p.x + p.w - 24.0f -
                theme::hint_width(font, "E", text::get(Id::common_close)),
      p.y + 17.0f, "E", text::get(Id::common_close));

  theme::draw_section_label(font, p.x + InventoryPanel::kGridX, p.y + 58.0f,
                            InventoryPanel::kStep * 9.0f - 6.0f,
                            text::get(Id::inventory_storage));
  theme::draw_section_label(font, p.x + InventoryPanel::kGridX, p.y + 200.0f,
                            InventoryPanel::kStep * 9.0f - 6.0f,
                            text::get(Id::inventory_hotbar));

  int hovered_backing = -1;
  const int count = static_cast<int>(kInventorySize);
  // Two passes: every well first, the selected slot last so its gold frame
  // sits above its neighbours; then icons and counts on top.
  for (int pass = 0; pass < 2; ++pass) {
    for (int visual = 0; visual < count; ++visual) {
      const int backing = InventoryPanel::backing_index(visual);
      const bool selected = backing == hotbar_index;
      if ((pass == 1) != selected) continue;
      const UiRect s =
          InventoryPanel::slot_rect(frame_width, frame_height, visual);
      const bool hovered = slot_hit(s, mouse_x, mouse_y);
      if (hovered) hovered_backing = backing;
      theme::draw_slot(s.x, s.y, s.w, s.h, selected, hovered);
      if (backing < hotbar::kSlots) {
        char key[2] = {static_cast<char>('1' + backing), '\0'};
        (void)r2d::draw_text(s.x + 4.0f, s.y + 2.0f, key, font,
                             theme::kTextMuted);
      }
      const auto& stack = inventory.slot(static_cast<std::size_t>(backing));
      if (stack.empty()) continue;
      hud::draw_item_icon(stack.item, s.x + 8.0f, s.y + 8.0f, 32.0f, font,
                          tiles);
      if (is_tool_item(stack.item)) {
        const auto max_wear = max_wear_of(stack.item);
        if (max_wear > 0) {
          const float fraction =
              static_cast<float>(remaining_durability(stack, max_wear)) /
              static_cast<float>(max_wear);
          theme::draw_progress(s.x + 6.0f, s.y + s.h - 9.0f, s.w - 12.0f,
                               5.0f, fraction,
                               theme::durability_color(fraction));
        }
      } else if (stack.count > 1) {
        theme::draw_stack_count(font, s.x, s.y, s.w, stack.count);
      }
    }
  }

  // Selected-item inspector.
  const UiRect ins = InventoryPanel::inspector(frame_width, frame_height);
  theme::draw_inset(ins.x, ins.y, ins.w, ins.h, theme::rgb(24, 27, 36));
  theme::draw_label_centered(font, ins.x, ins.w, ins.y + 8.0f,
                             text::get(Id::inventory_selected),
                             theme::kTextDim);
  const float well = 76.0f;
  const float well_x = std::floor(ins.x + (ins.w - well) * 0.5f);
  theme::draw_slot(well_x, ins.y + 34.0f, well, well, false, false);
  const auto& chosen = inventory.slot(static_cast<std::size_t>(hotbar_index));
  if (!chosen.empty()) {
    hud::draw_item_icon(chosen.item, well_x + 10.0f, ins.y + 44.0f, 56.0f,
                        font, tiles);
    const std::string name = theme::ellipsize(
        font, text::item_name(chosen.item), ins.w - 16.0f);
    theme::draw_label_centered(font, ins.x, ins.w, ins.y + 120.0f,
                               name.c_str(), theme::kGold);
    if (is_tool_item(chosen.item) && max_wear_of(chosen.item) > 0) {
      const auto max_wear = max_wear_of(chosen.item);
      const auto remaining = remaining_durability(chosen, max_wear);
      const float fraction =
          static_cast<float>(remaining) / static_cast<float>(max_wear);
      theme::draw_progress(ins.x + 14.0f, ins.y + 148.0f, ins.w - 28.0f, 8.0f,
                           fraction, theme::durability_color(fraction));
      char text[32];
      std::snprintf(text, sizeof(text), "%u / %u",
                    static_cast<unsigned>(remaining),
                    static_cast<unsigned>(max_wear));
      theme::draw_label_centered(font, ins.x, ins.w, ins.y + 162.0f, text,
                                 theme::kTextDim);
    } else {
      char text[32];
      text::format_to(text, Id::inventory_quantity_format,
                      static_cast<unsigned>(chosen.count));
      theme::draw_label_centered(font, ins.x, ins.w, ins.y + 146.0f, text,
                                 theme::kTextDim);
    }
  } else {
    theme::draw_label_centered(font, ins.x, ins.w, ins.y + 120.0f,
                               text::get(Id::inventory_empty_slot),
                               theme::kTextMuted, 0);
  }
  char slot_text[48];
  text::format_to(slot_text, Id::inventory_hotbar_slot_format,
                  hotbar_index + 1);
  theme::draw_label_centered(font, ins.x, ins.w, ins.y + ins.h - lh - 8.0f,
                             slot_text, theme::kTextMuted, 0);

  // Footer.
  const float fy = p.y + 296.0f;
  theme::rect(p.x + 24.0f, fy, p.w - 48.0f, 1.0f, theme::kInk);
  theme::rect(p.x + 24.0f, fy + 1.0f, p.w - 48.0f, 1.0f,
              theme::rgb(255, 255, 255, 24));
  const std::string footer = theme::ellipsize(
      font, text::get(Id::inventory_footer), p.w - 56.0f);
  theme::draw_label(font, p.x + 28.0f, fy + 12.0f, footer.c_str(),
                    theme::kTextMuted);

  // Tooltip for the hovered slot.
  if (hovered_backing >= 0) {
    const auto& stack = inventory.slot(static_cast<std::size_t>(hovered_backing));
    if (!stack.empty()) {
      const std::string name = text::item_name(stack.item);
      char detail[64]{};
      Color detail_color = theme::kTextDim;
      if (is_tool_item(stack.item) && max_wear_of(stack.item) > 0) {
        const auto max_wear = max_wear_of(stack.item);
        const auto remaining = remaining_durability(stack, max_wear);
        text::format_to(detail, Id::inventory_durability_format,
                        static_cast<unsigned>(remaining),
                        static_cast<unsigned>(max_wear));
        detail_color = theme::durability_color(
            static_cast<float>(remaining) / static_cast<float>(max_wear));
      } else if (hovered_backing < hotbar::kSlots) {
        text::format_to(detail, Id::inventory_select_hint_format,
                        static_cast<unsigned>(stack.count));
      } else {
        text::format_to(detail, Id::inventory_swap_hint_format,
                        static_cast<unsigned>(stack.count));
      }
      theme::draw_tooltip(font, mouse_x, mouse_y, frame_width, frame_height,
                          name.c_str(), detail, theme::kCream, detail_color);
    }
  }
}

void draw_crafting_view(const Inventory& inventory, const r2d::Font& font,
                        const std::array<r2d::Texture, atlas::kTileCount>&
                            tiles,
                        float frame_width, float frame_height, float mouse_x,
                        float mouse_y) {
  const float x = std::floor((frame_width - CraftPanel::kWidth) * 0.5f);
  const float y = std::floor((frame_height - CraftPanel::kHeight) * 0.5f);
  theme::draw_frame(x, y, CraftPanel::kWidth, CraftPanel::kHeight);
  theme::draw_panel_header(font, x, y, CraftPanel::kWidth,
                           text::get(Id::crafting_title));
  theme::draw_hint(
      font, x + CraftPanel::kWidth - 24.0f -
                theme::hint_width(font, "C", text::get(Id::common_close)),
      y + 17.0f, "C", text::get(Id::common_close));

  int ready_count = 0;
  for (const auto& recipe : kRecipes) {
    if (recipe_ready(inventory, recipe)) ++ready_count;
  }
  char ready_text[48];
  text::format_to(ready_text, Id::crafting_ready_count_format, ready_count,
                  static_cast<int>(kRecipes.size()));
  const float ready_w = font.measure_text(ready_text);
  theme::draw_section_label(font, x + 24.0f, y + 58.0f,
                            CraftPanel::kWidth - 48.0f - ready_w - 12.0f,
                            text::get(Id::crafting_recipes));
  theme::draw_label_right(font, x + CraftPanel::kWidth - 24.0f, y + 58.0f,
                          ready_text,
                          ready_count > 0 ? theme::kMossLight
                                          : theme::kTextMuted);

  int hovered_recipe = -1;
  for (std::size_t i = 0; i < kRecipes.size(); ++i) {
    const auto& recipe = kRecipes[i];
    const bool ready = recipe_ready(inventory, recipe);
    const float rx = x + CraftPanel::row_x(i);
    const float ry = y + CraftPanel::row_y(i);
    const UiRect row{rx, ry, CraftPanel::kRowW, CraftPanel::kRowH};
    const bool hovered = slot_hit(row, mouse_x, mouse_y);
    if (hovered) hovered_recipe = static_cast<int>(i);

    const Color fill = ready ? (hovered ? theme::rgb(34, 56, 40)
                                        : theme::rgb(26, 40, 31))
                             : (hovered ? theme::rgb(34, 38, 50)
                                        : theme::kSlate900);
    theme::draw_inset(row.x, row.y, row.w, row.h, fill);
    theme::rect(row.x + 1.0f, row.y + 1.0f, 3.0f, row.h - 2.0f,
                ready ? theme::kMoss : theme::kStoneDark);

    // Output icon in its own well; a ready recipe's well breathes green.
    if (ready) {
      theme::notched(row.x + 7.0f, row.y + 2.0f, 38.0f, 38.0f, 1.0f,
                     theme::with_alpha(
                         theme::kMoss,
                         40 + static_cast<int>(60.0f * theme::pulse(1.2f))));
    }
    theme::draw_slot(row.x + 9.0f, row.y + 4.0f, 34.0f, 34.0f, false, false);
    hud::draw_item_icon(recipe.output, row.x + 13.0f, row.y + 8.0f, 26.0f,
                        font, tiles);
    if (!ready) {
      theme::rect(row.x + 10.0f, row.y + 5.0f, 32.0f, 32.0f,
                  theme::rgb(18, 20, 28, 120));
    }

    // Name + output count.
    char title[128]{};
    text::format_to(title, Id::crafting_output_format,
                    text::item_name(recipe.output),
                    static_cast<unsigned>(recipe.output_count));
    const int function_key = input::craft_function_key_for_recipe(i);
    const bool has_key = function_key != 0;
    char key[16]{};
    float key_w = 0.0f;
    if (has_key) {
      text::format_to(key, Id::crafting_shortcut_format,
                      static_cast<unsigned>(function_key));
      key_w = theme::keycap_width(font, key);
    }
    const float text_x = row.x + 52.0f;
    const float text_w = row.w - 52.0f - (has_key ? key_w + 18.0f : 10.0f);
    const std::string fit = theme::ellipsize(font, title, text_w);
    theme::draw_label(font, text_x, row.y + 2.0f, fit.c_str(),
                      ready ? theme::kCream : theme::kTextDim);

    // Ingredient chips: icon + needed count, red when short.
    float cx = text_x;
    for (std::size_t k = 0; k < recipe.ingredient_count; ++k) {
      const auto& need = recipe.ingredients[k];
      const bool have_enough = inventory.count(need.item) >= need.count;
      hud::draw_item_icon(need.item, cx, row.y + 23.0f, 16.0f, font, tiles);
      if (!have_enough) {
        theme::rect(cx, row.y + 23.0f, 16.0f, 16.0f,
                    theme::rgb(190, 40, 36, 86));
      }
      char amount[24]{};
      if (have_enough) {
        std::snprintf(amount, sizeof(amount), "%u",
                      static_cast<unsigned>(need.count));
      } else {  // short: show how much of it is in the bag
        std::snprintf(amount, sizeof(amount), "%u/%u",
                      static_cast<unsigned>(inventory.count(need.item)),
                      static_cast<unsigned>(need.count));
      }
      const float aw = theme::draw_label(
          font, cx + 19.0f, row.y + 21.0f, amount,
          have_enough ? theme::kTextDim : theme::kRed);
      cx += 19.0f + aw + 12.0f;
    }

    if (has_key) {
      theme::draw_keycap(font, row.x + row.w - 10.0f - key_w, row.y + 10.0f,
                         key);
    }
  }

  // Footer.
  const float fy = y + 458.0f;
  theme::rect(x + 24.0f, fy, CraftPanel::kWidth - 48.0f, 1.0f, theme::kInk);
  theme::rect(x + 24.0f, fy + 1.0f, CraftPanel::kWidth - 48.0f, 1.0f,
              theme::rgb(255, 255, 255, 24));
  const std::string footer = theme::ellipsize(
      font, text::get(Id::crafting_footer), CraftPanel::kWidth - 56.0f);
  theme::draw_label(font, x + 28.0f, fy + 12.0f, footer.c_str(),
                    theme::kTextMuted);

  // Tooltip: what the hovered recipe needs.
  if (hovered_recipe >= 0) {
    const auto& recipe = kRecipes[static_cast<std::size_t>(hovered_recipe)];
    const bool ready = recipe_ready(inventory, recipe);
    std::string ingredients;
    for (std::size_t k = 0; k < recipe.ingredient_count; ++k) {
      if (k > 0) ingredients += ", ";
      ingredients +=
          std::to_string(static_cast<unsigned>(recipe.ingredients[k].count));
      ingredients += " x ";
      ingredients += text::item_name(recipe.ingredients[k].item);
    }
    const std::string needs = text::format(Id::crafting_needs_format,
                                           ingredients.c_str());
    const char* name = text::item_name(recipe.output);
    theme::draw_tooltip(font, mouse_x, mouse_y, frame_width, frame_height,
                        name, needs.c_str(), theme::kCream,
                        ready ? theme::kMossLight : theme::kRed);
  }
}

}  // namespace

void draw_inventory(const Inventory& inventory, int hotbar_index,
                    bool inventory_view, const r2d::Font& font,
                    const std::array<r2d::Texture, atlas::kTileCount>& tiles,
                    float frame_width, float frame_height, float mouse_x,
                    float mouse_y) {
  if (font.empty()) return;
  theme::draw_scrim(frame_width, frame_height);
  if (inventory_view) {
    draw_inventory_view(inventory, hotbar_index, font, tiles, frame_width,
                        frame_height, mouse_x, mouse_y);
  } else {
    draw_crafting_view(inventory, font, tiles, frame_width, frame_height,
                       mouse_x, mouse_y);
  }
}

}  // namespace voxel::menu_ui
