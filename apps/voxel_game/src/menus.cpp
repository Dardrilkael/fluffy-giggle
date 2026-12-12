// apps/voxel_game - menus.cpp: the modal screens' painting + click
// resolution. See menus.hpp.
#include "menus.hpp"

#include <cstdio>
#include <ctime>
#include <initializer_list>

#include "hud.hpp"
#include "item_defs.hpp"
#include "ui_theme.hpp"

namespace voxel::menu_ui {
namespace r2d = ws::ui::r2d;
namespace theme = voxel::ui_theme;

// --- the entry menu: engine-free geometry -----------------------------------

[[nodiscard]] inline bool entry_hit(const UiRect& rect, float x,
                                   float y) noexcept {
  return x >= rect.x && x < rect.x + rect.w &&
         y >= rect.y && y < rect.y + rect.h;
}

[[nodiscard]] inline std::string last_played_label(
    std::int64_t unix_seconds) {
  if (unix_seconds <= 0) return "NEVER PLAYED";
  const std::time_t timestamp = static_cast<std::time_t>(unix_seconds);
  std::tm utc{};
#if defined(_WIN32)
  if (gmtime_s(&utc, &timestamp) != 0) return "UNKNOWN";
#else
  if (gmtime_r(&timestamp, &utc) == nullptr) return "UNKNOWN";
#endif
  char label[24]{};
  if (std::strftime(label, sizeof(label), "%Y-%m-%d", &utc) == 0)
    return "UNKNOWN";
  return label;
}

[[nodiscard]] inline UiRect entry_panel(float frame_width,
                                        float frame_height) {
  const float width =
      std::min(1120.0f, std::max(288.0f, frame_width - 24.0f));
  const float height =
      std::min(640.0f, std::max(420.0f, frame_height - 24.0f));
  return {(frame_width - width) * 0.5f,
          (frame_height - height) * 0.5f, width, height};
}

[[nodiscard]] inline std::array<UiRect, 3> entry_seed_controls(
    float frame_width, float frame_height) {
  const UiRect panel = entry_panel(frame_width, frame_height);
  const float y = panel.y + 142.0f;
  return {{{panel.x + 560.0f, y, 46.0f, 34.0f},
           {panel.x + 616.0f, y, 46.0f, 34.0f},
           {panel.x + 672.0f, y, panel.w - 700.0f, 34.0f}}};
}

inline constexpr std::size_t kEntryWorldRows = 5;

[[nodiscard]] inline std::array<UiRect, kEntryWorldRows> entry_world_rows(
    float frame_width, float frame_height) {
  const UiRect panel = entry_panel(frame_width, frame_height);
  std::array<UiRect, kEntryWorldRows> rows{};
  for (std::size_t i = 0; i < rows.size(); ++i) {
    rows[i] = {panel.x + 28.0f,
               panel.y + 118.0f + static_cast<float>(i) * 54.0f,
               512.0f, 48.0f};
  }
  return rows;
}

[[nodiscard]] inline std::array<UiRect, 4> entry_world_actions(
    float frame_width, float frame_height) {
  const UiRect panel = entry_panel(frame_width, frame_height);
  return {{{panel.x + 28.0f, panel.y + 496.0f, 250.0f, 38.0f},
           {panel.x + 290.0f, panel.y + 496.0f, 250.0f, 38.0f},
           {panel.x + 28.0f, panel.y + 544.0f, 250.0f, 38.0f},
           {panel.x + 290.0f, panel.y + 544.0f, 250.0f, 38.0f}}};
}

[[nodiscard]] inline std::array<UiRect, 4> entry_buttons(
    float frame_width, float frame_height) {
  const UiRect panel = entry_panel(frame_width, frame_height);
  const float width = panel.w - 600.0f;
  const float x = panel.x + 550.0f;
  return {{{x, panel.y + 226.0f, width, 48.0f},
           {x, panel.y + 284.0f, width, 48.0f},
           {x, panel.y + 342.0f, width, 48.0f},
           {x, panel.y + 400.0f, width, 48.0f}}};
}

EntryAction entry_click(const EntryModel& model, float frame_width,
                        float frame_height, float mouse_x, float mouse_y) {
  EntryAction action{};
  const UiRect panel = entry_panel(frame_width, frame_height);
  const UiRect raw_tab{panel.x + 28.0f, panel.y + 82.0f, 132.0f, 28.0f};
  const UiRect rgb_tab{panel.x + 166.0f, panel.y + 82.0f, 132.0f, 28.0f};
  const UiRect close_preview{panel.x + 408.0f, panel.y + 82.0f, 132.0f, 28.0f};
  if (model.preview_loaded && entry_hit(raw_tab, mouse_x, mouse_y)) {
    action.kind = EntryAction::Kind::TabRaw;
    return action;
  }
  if (model.preview_loaded && entry_hit(rgb_tab, mouse_x, mouse_y)) {
    action.kind = EntryAction::Kind::TabRgb;
    return action;
  }
  if (model.preview_loaded && entry_hit(close_preview, mouse_x, mouse_y)) {
    action.kind = EntryAction::Kind::ClosePreview;
    return action;
  }

  if (!model.preview_loaded && !model.catalog_busy) {
    const std::size_t begin = static_cast<std::size_t>(
        std::max(0, model.world_page)) * kEntryWorldRows;
    const auto rows = entry_world_rows(frame_width, frame_height);
    for (std::size_t i = 0; i < rows.size(); ++i) {
      if (begin + i < model.worlds.size() &&
          entry_hit(rows[i], mouse_x, mouse_y)) {
        return {EntryAction::Kind::SelectWorld, model.worlds[begin + i].id};
      }
    }
    const UiRect previous{panel.x + 28.0f, panel.y + 398.0f, 120.0f, 30.0f};
    const UiRect next{panel.x + 420.0f, panel.y + 398.0f, 120.0f, 30.0f};
    if (model.world_page > 0 && entry_hit(previous, mouse_x, mouse_y)) {
      action.kind = EntryAction::Kind::WorldPrevious;
      return action;
    }
    if (begin + kEntryWorldRows < model.worlds.size() &&
        entry_hit(next, mouse_x, mouse_y)) {
      action.kind = EntryAction::Kind::WorldNext;
      return action;
    }
    const auto world_actions = entry_world_actions(frame_width, frame_height);
    if (entry_hit(world_actions[0], mouse_x, mouse_y)) {
      action.kind = EntryAction::Kind::CreateWorld;
      return action;
    }
    if (entry_hit(world_actions[1], mouse_x, mouse_y)) {
      action.kind = EntryAction::Kind::ImportLegacy;
      return action;
    }
    if (model.selected_world != 0 &&
        entry_hit(world_actions[2], mouse_x, mouse_y)) {
      action.kind = EntryAction::Kind::RenameWorld;
      return action;
    }
    if (model.selected_world != 0 &&
        entry_hit(world_actions[3], mouse_x, mouse_y)) {
      action.kind = EntryAction::Kind::DeleteWorld;
      return action;
    }
  }

  const auto seed_controls = entry_seed_controls(frame_width, frame_height);
  if (!model.generating && !model.catalog_busy &&
      entry_hit(seed_controls[0], mouse_x, mouse_y)) {
    action.kind = EntryAction::Kind::SeedDec;
    return action;
  }
  if (!model.generating && !model.catalog_busy &&
      entry_hit(seed_controls[1], mouse_x, mouse_y)) {
    action.kind = EntryAction::Kind::SeedInc;
    return action;
  }
  if (!model.generating && !model.catalog_busy &&
      entry_hit(seed_controls[2], mouse_x, mouse_y)) {
    action.kind = EntryAction::Kind::SeedRandom;
    return action;
  }

  const auto buttons = entry_buttons(frame_width, frame_height);
  if (entry_hit(buttons[0], mouse_x, mouse_y)) {
    action.kind = EntryAction::Kind::Generate;
  } else if (!model.generating && entry_hit(buttons[1], mouse_x, mouse_y)) {
    action.kind = EntryAction::Kind::LoadSaved;
  } else if (!model.generating && !model.catalog_busy &&
             model.selected_world != 0 &&
             entry_hit(buttons[2], mouse_x, mouse_y)) {
    action.kind = EntryAction::Kind::Play;
  } else if (!model.generating && !model.catalog_busy &&
             entry_hit(buttons[3], mouse_x, mouse_y)) {
    action.kind = EntryAction::Kind::Quit;
  }
  return action;
}

// --- the entry menu: painting -------------------------------------------------

void draw_entry_button(
    const UiRect& bounds, const char* label, bool hovered, bool disabled,
    const r2d::Font& font,
    theme::ButtonTone tone = theme::ButtonTone::secondary) {
  theme::draw_button(bounds.x, bounds.y, bounds.w, bounds.h,
                     tone, hovered, disabled);
  const float text_width =
      r2d::draw_text(-1000.0f, -1000.0f, label, font);
  (void)r2d::draw_text(
      bounds.x + (bounds.w - text_width) * 0.5f,
      bounds.y + (bounds.h - 16.0f) * 0.5f,
      label, font, theme::button_text(disabled));
}

void draw_entry_background(bool preview_loaded, float frame_width,
                           float frame_height) {
  if (preview_loaded) {
    r2d::draw_quad(0.0f, 0.0f, frame_width, frame_height,
                   r2d::rgba(106, 156, 190));
    return;
  }

  // A light-weight, static block-landscape backdrop keeps the title screen
  // recognizably a voxel game without loading a world or touching the 3D
  // renderer. The real world is still loaded only after PLAY WORLD.
  r2d::draw_quad(0.0f, 0.0f, frame_width, frame_height,
                 r2d::rgba(108, 161, 202));
  const float horizon = frame_height * 0.70f;
  const float block = 36.0f;
  r2d::draw_quad(frame_width * 0.12f, horizon - 108.0f, 144.0f, 108.0f,
                 r2d::rgba(91, 133, 161));
  r2d::draw_quad(frame_width * 0.12f + 36.0f, horizon - 144.0f,
                 72.0f, 36.0f, r2d::rgba(91, 133, 161));
  r2d::draw_quad(frame_width * 0.58f, horizon - 144.0f, 216.0f, 144.0f,
                 r2d::rgba(82, 126, 157));
  r2d::draw_quad(frame_width * 0.58f + 72.0f, horizon - 180.0f,
                 72.0f, 36.0f, r2d::rgba(82, 126, 157));
  r2d::draw_quad(0.0f, horizon, frame_width, frame_height - horizon,
                 r2d::rgba(71, 112, 67));
  r2d::draw_quad(0.0f, horizon + 18.0f, frame_width,
                 frame_height - horizon - 18.0f,
                 r2d::rgba(112, 83, 57));
  for (float x = 0.0f; x < frame_width; x += block) {
    const float top = horizon + ((static_cast<int>(x / block) % 3) - 1) * 12.0f;
    r2d::draw_quad(x, top, block, 18.0f, r2d::rgba(91, 139, 75));
    r2d::draw_quad(x, top + 18.0f, block, 36.0f,
                   r2d::rgba(104, 78, 57));
  }
  // A few pixel-block trees frame the title area.
  for (float x : {frame_width * 0.07f, frame_width * 0.83f}) {
    r2d::draw_quad(x + 12.0f, horizon - 72.0f, 18.0f, 72.0f,
                   r2d::rgba(94, 69, 45));
    r2d::draw_quad(x - 12.0f, horizon - 116.0f, 66.0f, 48.0f,
                   r2d::rgba(48, 103, 59));
    r2d::draw_quad(x, horizon - 144.0f, 42.0f, 30.0f,
                   r2d::rgba(56, 119, 66));
  }
}

void draw_entry(const EntryModel& model, const r2d::Font& font,
                const r2d::Texture& preview_texture, float frame_width,
                float frame_height, float mouse_x, float mouse_y) {
  if (font.empty()) return;
  const UiRect panel = entry_panel(frame_width, frame_height);
  r2d::draw_quad(0.0f, 0.0f, frame_width, frame_height, theme::overlay());
  theme::draw_panel(panel.x, panel.y, panel.w, panel.h);
  r2d::draw_quad(panel.x + 3.0f, panel.y + 3.0f,
                 panel.w - 6.0f, 64.0f, theme::panel_header());
  r2d::draw_quad(panel.x + 3.0f, panel.y + 65.0f,
                 panel.w - 6.0f, 2.0f, theme::divider());
  r2d::draw_quad(panel.x + 18.0f, panel.y + 67.0f,
                 panel.w - 36.0f, 1.5f, theme::divider());

  const char* title = "VOXEL WORLDS";
  const float title_width =
      r2d::draw_text(-1000.0f, -1000.0f, title, font);
  (void)r2d::draw_text(panel.x + 28.0f, panel.y + 22.0f, title, font,
                       theme::text_primary());
  (void)r2d::draw_text(panel.x + 28.0f + title_width + 18.0f,
                       panel.y + 25.0f, "EXPLORE  /  CREATE  /  SURVIVE",
                       font, theme::text_secondary());

  // Left side: stable-ID worlds, or the explicitly requested PNG preview.
  const float preview_x = panel.x + 28.0f;
  const float preview_y = panel.y + 118.0f;
  constexpr float preview_size = 512.0f;
  if (model.preview_loaded) {
    const UiRect raw_tab{panel.x + 28.0f, panel.y + 82.0f, 132.0f, 28.0f};
    const UiRect rgb_tab{panel.x + 166.0f, panel.y + 82.0f, 132.0f, 28.0f};
    const UiRect close{panel.x + 408.0f, panel.y + 82.0f, 132.0f, 28.0f};
    r2d::draw_quad(raw_tab.x, raw_tab.y, raw_tab.w, raw_tab.h,
                   model.combined_rgb ? theme::surface() : theme::accent());
    r2d::draw_quad(rgb_tab.x, rgb_tab.y, rgb_tab.w, rgb_tab.h,
                   model.combined_rgb ? theme::accent() : theme::surface());
    draw_entry_button(close, "WORLD LIST",
                      entry_hit(close, mouse_x, mouse_y), false, font);
    (void)r2d::draw_text(raw_tab.x + 13.0f, raw_tab.y + 7.0f, "RAW RGBA",
                         font, r2d::rgba(239, 243, 229));
    (void)r2d::draw_text(rgb_tab.x + 13.0f, rgb_tab.y + 7.0f, "COMBINED RGB",
                         font, r2d::rgba(239, 243, 229));
    theme::draw_panel(preview_x - 2.0f, preview_y - 2.0f,
                      preview_size + 4.0f, preview_size + 4.0f);
    if (preview_texture.id != 0) {
      r2d::draw_quad(preview_x, preview_y, preview_size, preview_size,
                     r2d::rgba(255, 255, 255, 255), preview_texture);
    }
  } else {
    (void)r2d::draw_text(panel.x + 28.0f, panel.y + 88.0f, "WORLD SAVES",
                         font, theme::text_secondary());
    const auto rows = entry_world_rows(frame_width, frame_height);
    const std::size_t begin = static_cast<std::size_t>(
        std::max(0, model.world_page)) * kEntryWorldRows;
    for (std::size_t i = 0; i < rows.size(); ++i) {
      const UiRect& row = rows[i];
      if (begin + i >= model.worlds.size()) {
        theme::draw_slot(row.x, row.y, row.w, row.h, false, false);
        continue;
      }
      const EntryWorld& world = model.worlds[begin + i];
      const bool selected = world.id == model.selected_world;
      const bool hovered = entry_hit(row, mouse_x, mouse_y);
      theme::draw_slot(row.x, row.y, row.w, row.h, selected, hovered);
      if (selected) {
        r2d::draw_quad(row.x + 3.0f, row.y + 3.0f, 3.0f,
                       row.h - 6.0f, theme::accent_bright());
      }
      (void)r2d::draw_text(row.x + 14.0f, row.y + 6.0f, world.name.c_str(),
                           font, theme::text_primary());
      char details[96]{};
      const std::string played = last_played_label(
          world.last_played_unix_seconds);
      std::snprintf(details, sizeof(details), "SEED %u  |  LAST PLAYED %s",
                    world.seed, played.c_str());
      (void)r2d::draw_text(row.x + 14.0f, row.y + 27.0f, details, font,
                           theme::text_secondary());
    }
    if (model.worlds.empty()) {
      theme::draw_panel(panel.x + 28.0f, panel.y + 118.0f,
                        512.0f, 100.0f);
      (void)r2d::draw_text(panel.x + 48.0f, panel.y + 145.0f,
                           "YOUR NEXT ADVENTURE STARTS HERE", font,
                           theme::text_primary());
      (void)r2d::draw_text(panel.x + 48.0f, panel.y + 170.0f,
                           "Enter a name below, choose a seed, and create a world.",
                           font, theme::text_secondary());
    }
    draw_entry_button({panel.x + 28.0f, panel.y + 398.0f, 120.0f, 30.0f},
                      "PREVIOUS", false, model.world_page <= 0, font);
    draw_entry_button({panel.x + 420.0f, panel.y + 398.0f, 120.0f, 30.0f},
                      "NEXT", false,
                      begin + kEntryWorldRows >= model.worlds.size(), font);
    char page[48]{};
    std::snprintf(page, sizeof(page), "page %d / %d", model.world_page + 1,
                  std::max(1, static_cast<int>(
                      (model.worlds.size() + kEntryWorldRows - 1) /
                      kEntryWorldRows)));
    (void)r2d::draw_text(panel.x + 232.0f, panel.y + 406.0f, page, font,
                         theme::text_muted());
    (void)r2d::draw_text(panel.x + 28.0f, panel.y + 440.0f,
                         "WORLD NAME  (type here; Backspace edits)", font,
                         theme::text_secondary());
    theme::draw_slot(panel.x + 28.0f, panel.y + 460.0f,
                     512.0f, 28.0f, false, false);
    r2d::draw_quad(panel.x + 34.0f, panel.y + 461.0f, 500.0f, 1.0f,
                   theme::border());
    (void)r2d::draw_text(panel.x + 40.0f, panel.y + 467.0f,
                         model.world_name.c_str(), font,
                         theme::text_primary());
    const auto actions = entry_world_actions(frame_width, frame_height);
    const char* labels[4] = {"CREATE WORLD", "IMPORT CURRENT SEED",
                             "RENAME SELECTED", "DELETE SELECTED"};
    constexpr theme::ButtonTone tones[4] = {
        theme::ButtonTone::primary, theme::ButtonTone::secondary,
        theme::ButtonTone::quiet, theme::ButtonTone::danger};
    for (std::size_t i = 0; i < actions.size(); ++i) {
      const bool disabled = model.catalog_busy ||
                            (i >= 2 && model.selected_world == 0);
      draw_entry_button(actions[i], labels[i],
                        !disabled && entry_hit(actions[i], mouse_x, mouse_y),
                        disabled, font, tones[i]);
    }
  }

  // Right side: seed controls and actions.
  const float controls_x = panel.x + 560.0f;
  (void)r2d::draw_text(controls_x, panel.y + 94.0f,
                       "WORLD SEED", font, theme::text_secondary());
  char seed_text[48]{};
  std::snprintf(seed_text, sizeof(seed_text), "%u", model.seed);
  theme::draw_slot(controls_x + 118.0f, panel.y + 86.0f,
                   132.0f, 30.0f, false, false);
  (void)r2d::draw_text(controls_x + 130.0f, panel.y + 94.0f,
                       seed_text, font, theme::text_primary());
  if (model.combined_rgb) {
    (void)r2d::draw_text(controls_x, panel.y + 190.0f,
                         "RGB uses source R, G and B bytes directly.", font,
                         theme::text_secondary());
    (void)r2d::draw_text(controls_x, panel.y + 208.0f,
                         "No palette, scaling or channel remapping.", font,
                         theme::text_secondary());
    (void)r2d::draw_text(controls_x, panel.y + 226.0f,
                         "Biome ID remains available in RAW RGBA.", font,
                         theme::text_secondary());
  } else {
    (void)r2d::draw_text(controls_x, panel.y + 190.0f,
                         "R: height MSB    G: height LSB", font,
                         theme::text_secondary());
    (void)r2d::draw_text(controls_x, panel.y + 208.0f,
                         "B: material/flags    A: biome ID", font,
                         theme::text_secondary());
  }
  const auto controls = entry_seed_controls(frame_width, frame_height);
  for (const auto& control : controls) {
    const bool hovered = entry_hit(control, mouse_x, mouse_y);
    theme::draw_button(control.x, control.y, control.w, control.h,
                       theme::ButtonTone::quiet, hovered, model.catalog_busy);
  }
  (void)r2d::draw_text(controls[0].x + 17.0f, controls[0].y + 9.0f,
                       "-", font, r2d::rgba(245, 245, 235));
  (void)r2d::draw_text(controls[1].x + 17.0f, controls[1].y + 9.0f,
                       "+", font, r2d::rgba(245, 245, 235));
  (void)r2d::draw_text(controls[2].x + 12.0f, controls[2].y + 9.0f,
                       "randomize", font, r2d::rgba(225, 233, 218));

  const auto buttons = entry_buttons(frame_width, frame_height);
  const char* labels[4] = {
      model.generating ? "GENERATING..." : "GENERATE PREVIEW MAP",
      "OPEN SAVED MAP PREVIEW", "PLAY WORLD", "QUIT GAME"};
  constexpr theme::ButtonTone tones[4] = {
      theme::ButtonTone::secondary, theme::ButtonTone::quiet,
      theme::ButtonTone::primary, theme::ButtonTone::danger};
  for (std::size_t i = 0; i < buttons.size(); ++i) {
    const bool disabled = (model.generating && i != 0u) ||
                          (i == 1u && !model.saved_available) ||
                          (i == 2u && (model.catalog_busy ||
                                       model.selected_world == 0)) ||
                          (i == 3u && model.catalog_busy);
    const bool hovered =
        !disabled && entry_hit(buttons[i], mouse_x, mouse_y);
    draw_entry_button(buttons[i], labels[i], hovered, disabled, font,
                      tones[i]);
  }
  if (model.status != nullptr && !model.status->empty()) {
    theme::draw_panel(controls_x, panel.y + 494.0f,
                      std::max(0.0f, panel.w - 584.0f), 36.0f);
    (void)r2d::draw_text(controls_x + 8.0f, panel.y + 504.0f,
                         model.status->c_str(), font,
                         theme::text_secondary());
  }
}

// --- the pause menu -----------------------------------------------------------

void draw_pause(float frame_width, float frame_height, float mouse_x,
                float mouse_y, const r2d::Font& font) {
  if (font.empty()) {
    return;
  }
  // The modal shade: the frame darkened under the menu, the classic
  // "game is paused" read, drawn over the world + HUD beneath.
  r2d::draw_quad(0.0f, 0.0f, frame_width, frame_height, theme::overlay());

  const auto buttons = menu::layout(frame_width, frame_height);
  const float panel_x = buttons[0].x - 30.0f;
  const float panel_y = buttons[0].y - 78.0f;
  const float panel_w = buttons[0].w + 60.0f;
  const float panel_h = (buttons[1].y + buttons[1].h) - panel_y + 30.0f;
  theme::draw_panel(panel_x, panel_y, panel_w, panel_h);
  r2d::draw_quad(panel_x + 3.0f, panel_y + 3.0f, panel_w - 6.0f,
                 50.0f, theme::panel_header());
  r2d::draw_quad(panel_x + 14.0f, panel_y + 53.0f, panel_w - 28.0f, 1.5f,
                 theme::divider());

  const char* pause_title = "PAUSED";
  const float title_width =
      r2d::draw_text(-1000.0f, -1000.0f, pause_title, font);
  (void)r2d::draw_text(panel_x + (panel_w - title_width) * 0.5f,
                       panel_y + 18.0f, pause_title, font,
                       theme::text_primary());

  // The buttons: the hovered one brightens (the live mouse position
  // is the OS cursor's own - the pointer is free while the menu is
  // up), the rest sit at rest.
  static constexpr const char* kLabels[menu::kButtonCount] = {
      "RESUME  /  ESC", "QUIT GAME"};
  for (int i = 0; i < menu::kButtonCount; ++i) {
    const menu::Button& b = buttons[static_cast<std::size_t>(i)];
    const bool hovered = menu::hit(b, mouse_x, mouse_y);
    const auto tone = i == 0 ? theme::ButtonTone::primary
                             : theme::ButtonTone::danger;
    theme::draw_button(b.x, b.y, b.w, b.h, tone, hovered, false);
    const float tw = r2d::draw_text(-1000.0f, -1000.0f, kLabels[i], font);
    (void)r2d::draw_text(b.x + (b.w - tw) * 0.5f,
                         b.y + b.h * 0.5f - 8.0f, kLabels[i], font,
                         theme::text_primary());
  }
}

// --- the settings panel ---------------------------------------------------------

SettingsClick settings_click(float frame_width, float frame_height,
                             float mouse_x, float mouse_y) {
  const int index = settings_menu::selected(frame_width, frame_height,
                                           mouse_x, mouse_y);
  if (index < 0) return {};
  const auto sliders = settings_menu::layout(frame_width, frame_height);
  return {index, settings_menu::value_from_x(
                     sliders[static_cast<std::size_t>(index)], mouse_x)};
}

void draw_settings(const SettingsValues& values, float frame_width,
                   float frame_height, const r2d::Font& font) {
  if (font.empty()) return;
  const float x =
      (frame_width - settings_menu::kPanelWidth) * 0.5f;
  const float y =
      (frame_height - settings_menu::kPanelHeight) * 0.5f;
  r2d::draw_quad(0, 0, frame_width, frame_height, theme::overlay());
  theme::draw_panel(x, y, settings_menu::kPanelWidth,
                    settings_menu::kPanelHeight);
  r2d::draw_quad(x + 3.0f, y + 3.0f,
                 settings_menu::kPanelWidth - 6.0f, 46.0f,
                 theme::panel_header());
  r2d::draw_quad(x + 16, y + 50, settings_menu::kPanelWidth - 32, 1.5f,
                 theme::divider());
  (void)r2d::draw_text(x + 22, y + 15, "SETTINGS", font,
                       theme::text_primary());
  (void)r2d::draw_text(x + 365, y + 17, "P / ESC  CLOSE", font,
                       theme::text_secondary());
  const auto sliders = settings_menu::layout(frame_width, frame_height);
  const float slider_values[settings_menu::kSliderCount] = {
      values.mouse_sensitivity, values.fov_degrees,
      values.render_distance};
  const char* labels[settings_menu::kSliderCount] = {
      "Mouse sensitivity", "Field of view", "Render distance"};
  char formatted[settings_menu::kSliderCount][32]{};
  std::snprintf(formatted[0], sizeof(formatted[0]), "%.4f",
                slider_values[0]);
  std::snprintf(formatted[1], sizeof(formatted[1]), "%.0f deg",
                slider_values[1]);
  std::snprintf(formatted[2], sizeof(formatted[2]), "%.0f blocks",
                slider_values[2]);
  for (int i = 0; i < settings_menu::kSliderCount; ++i) {
    const auto& slider = sliders[static_cast<std::size_t>(i)];
    const float t = (slider_values[i] - slider.minimum) /
                    (slider.maximum - slider.minimum);
    const float knob_x = slider.bounds.x + t * slider.bounds.w;
    (void)r2d::draw_text(slider.bounds.x, slider.bounds.y - 30.0f,
                         labels[i], font, theme::text_primary());
    (void)r2d::draw_text(slider.bounds.x + slider.bounds.w - 90.0f,
                         slider.bounds.y - 30.0f, formatted[i], font,
                         theme::accent_bright());
    r2d::draw_quad(slider.bounds.x, slider.bounds.y,
                   slider.bounds.w, slider.bounds.h,
                   r2d::rgba(70, 70, 70, 255));
    r2d::draw_quad(slider.bounds.x + 1.0f, slider.bounds.y + 1.0f,
                   slider.bounds.w - 2.0f, slider.bounds.h - 2.0f,
                   r2d::rgba(145, 145, 145, 255));
    r2d::draw_quad(slider.bounds.x + 1.0f, slider.bounds.y + 1.0f,
                   std::max(0.0f, slider.bounds.w * t - 2.0f),
                   slider.bounds.h - 2.0f, theme::accent());
    r2d::draw_quad(knob_x - 6.0f, slider.bounds.y - 5.0f, 12.0f,
                   slider.bounds.h + 10.0f, r2d::rgba(245, 245, 245, 255));
    r2d::draw_quad(knob_x - 6.0f, slider.bounds.y - 5.0f, 12.0f,
                   2.0f, r2d::rgba(255, 255, 255, 255));
    r2d::draw_quad(knob_x - 6.0f, slider.bounds.y + slider.bounds.h + 3.0f,
                   12.0f, 2.0f, r2d::rgba(65, 65, 65, 255));
  }
  (void)r2d::draw_text(x + 32, y + 272,
                       "Click a track to adjust  |  Changes apply immediately",
                       font, theme::text_muted());
}

// --- the inventory + crafting panels ---------------------------------------------

InventoryAction inventory_click(bool inventory_view, float frame_width,
                                float frame_height, float mouse_x,
                                float mouse_y) {
  if (inventory_view) {
    const float x = frame_width * 0.5f - 350.0f;
    const float y = (frame_height - 370.0f) * 0.5f;
    const float gx = x + 28.0f, gy = y + 100.0f;
    for (int i = 0; i < static_cast<int>(kInventorySize); ++i) {
      const int col = i % 9, row = i / 9;
      const int slot_index = row < 2 ? 9 + row * 9 + col : col;
      const float sx = gx + static_cast<float>(col) * 54.0f;
      const float sy = gy + static_cast<float>(row) * 56.0f +
                       (row >= 2 ? 16.0f : 0.0f);
      if (mouse_x < sx || mouse_x > sx + 48.0f ||
          mouse_y < sy || mouse_y > sy + 48.0f) {
        continue;
      }
      if (slot_index < hotbar::kSlots) {
        return {InventoryAction::Kind::SelectHotbar, slot_index};
      }
      return {InventoryAction::Kind::SwapSlot, slot_index};
    }
  } else {
    const float x = (frame_width - CraftPanel::kWidth) * 0.5f;
    const float y = (frame_height - CraftPanel::kHeight) * 0.5f;
    for (std::size_t i = 0; i < kRecipes.size(); ++i) {
      const float rx = x + CraftPanel::row_x(i);
      const float ry = y + CraftPanel::row_y(i);
      if (mouse_x >= rx && mouse_x <= rx + CraftPanel::kRowW &&
          mouse_y >= ry && mouse_y <= ry + CraftPanel::kRowH) {
        return {InventoryAction::Kind::Craft, static_cast<int>(i)};
      }
    }
  }
  return {};
}

void draw_inventory(const Inventory& inventory, int hotbar,
                    bool inventory_view, const r2d::Font& font,
                    const std::array<r2d::Texture, atlas::kTileCount>& tiles,
                    float frame_width, float frame_height, float mouse_x,
                    float mouse_y) {
  if (font.empty()) return;
  const float panel_w = inventory_view ? 700.0f : CraftPanel::kWidth;
  const float panel_h = inventory_view ? 370.0f : CraftPanel::kHeight;
  const float x = (frame_width - panel_w) * 0.5f;
  const float y = (frame_height - panel_h) * 0.5f;

  // Darkened world view + the stone-gray inventory panel.
  r2d::draw_quad(0, 0, frame_width, frame_height, theme::overlay());
  theme::draw_panel(x, y, panel_w, panel_h);
  r2d::draw_quad(x + 3.0f, y + 3.0f, panel_w - 6.0f, 46.0f,
                 theme::panel_header());
  r2d::draw_quad(x + 16, y + 49, panel_w - 32, 1.5f, theme::divider());

  if (inventory_view) {
    (void)r2d::draw_text(x + 22, y + 15, "INVENTORY",
                         font, theme::text_primary());
    (void)r2d::draw_text(x + panel_w - 178, y + 17,
                         "E  CLOSE", font, theme::text_secondary());

    (void)r2d::draw_text(x + 28, y + 72, "INVENTORY",
                         font, theme::text_secondary());
    const float gx = x + 28.0f, gy = y + 100.0f;
    r2d::draw_quad(x + 28.0f, y + 220.0f, 488.0f, 1.0f,
                   theme::divider());
    (void)r2d::draw_text(x + 28.0f, y + 207.0f, "HOTBAR",
                         font, theme::text_secondary());
    for (int i = 0; i < static_cast<int>(kInventorySize); ++i) {
      const int col = i % 9, row = i / 9;
      // Storage first, hotbar last, without changing the backing slot indices.
      const int slot_index = row < 2 ? 9 + row * 9 + col : col;
      const float sx = gx + static_cast<float>(col) * 54.0f;
      const float sy = gy + static_cast<float>(row) * 56.0f +
                       (row >= 2 ? 16.0f : 0.0f);
      const bool selected = slot_index == hotbar;
      const bool hovered = mouse_x >= sx && mouse_x <= sx + 48.0f &&
                           mouse_y >= sy && mouse_y <= sy + 48.0f;
      const auto& stack = inventory.slot(static_cast<std::size_t>(slot_index));
      theme::draw_slot(sx, sy, 48.0f, 48.0f, selected, hovered);
      if (!stack.empty()) {
        hud::draw_item_icon(stack.item, sx + 8, sy + 7, 31, font, tiles);
        char amount[8];
        std::snprintf(amount, sizeof(amount), "%u", stack.count);
        (void)r2d::draw_text(sx + 30, sy + 33, amount, font,
                             r2d::rgba(0, 0, 0, 235));
        (void)r2d::draw_text(sx + 29, sy + 32, amount, font,
                             r2d::rgba(255, 255, 255));
      }
      if (slot_index < hotbar::kSlots) {
        char key[2] = {static_cast<char>('1' + slot_index), '\0'};
        (void)r2d::draw_text(sx + 4, sy + 3, key, font,
                             r2d::rgba(55, 55, 55, 255));
      }
    }

    // Selected-item inspector.
    const float ix = x + 525.0f, iy = y + 76.0f;
    theme::draw_panel(ix, iy, 150.0f, 220.0f);
    (void)r2d::draw_text(ix + 14, iy + 14, "SELECTED",
                         font, theme::text_secondary());
    const auto& selected_stack =
        inventory.slot(static_cast<std::size_t>(hotbar));
    if (!selected_stack.empty()) {
      hud::draw_item_icon(selected_stack.item, ix + 48, iy + 48, 54, font,
                          tiles);
      (void)r2d::draw_text(ix + 14, iy + 116,
                           items::name(selected_stack.item), font,
                           theme::text_primary());
      char count[32];
      std::snprintf(count, sizeof(count), "Quantity: %u",
                    selected_stack.count);
      (void)r2d::draw_text(ix + 14, iy + 143, count, font,
                           theme::text_secondary());
    } else {
      (void)r2d::draw_text(ix + 14, iy + 58, "Empty slot", font,
                           theme::text_muted());
    }
    (void)r2d::draw_text(
        x + 28, y + panel_h - 34,
        "Click a hotbar slot to select  |  Click another item to swap it into the hotbar",
        font, theme::text_muted());
  } else {
    (void)r2d::draw_text(x + 22, y + 15, "CRAFTING",
                         font, theme::text_primary());
    (void)r2d::draw_text(x + panel_w - 172, y + 17,
                         "C  CLOSE", font, theme::text_secondary());
    (void)r2d::draw_text(x + 24, y + 72, "RECIPES",
                         font, theme::text_secondary());
    for (std::size_t i = 0; i < kRecipes.size(); ++i) {
      const auto& recipe = kRecipes[i];
      const bool ready = recipe_ready(inventory, recipe);
      const float rx = x + CraftPanel::row_x(i);
      const float ry = y + CraftPanel::row_y(i);
      const bool hovered = mouse_x >= rx && mouse_x <= rx + CraftPanel::kRowW &&
                           mouse_y >= ry && mouse_y <= ry + CraftPanel::kRowH;
      theme::draw_slot(rx, ry, CraftPanel::kRowW, CraftPanel::kRowH,
                       false, hovered);
      r2d::draw_quad(rx + 2.0f, ry + 2.0f, 3.0f,
                     CraftPanel::kRowH - 4.0f,
                     ready ? r2d::rgba(91, 160, 68, 255)
                           : r2d::rgba(85, 85, 85, 255));
      hud::draw_item_icon(recipe.output, rx + 5, ry + 5, 24, font, tiles);
      char output[48];
      std::snprintf(output, sizeof(output), "%s x%u",
                    items::name(recipe.output), recipe.output_count);
      (void)r2d::draw_text(rx + 36, ry + 3, output, font,
                           r2d::rgba(242, 241, 229));
      if (i < static_cast<std::size_t>(CraftPanel::kMaxShortcuts)) {
        char key[16];
        std::snprintf(key, sizeof(key), "F%u",
                      static_cast<unsigned>(i + 1));
        (void)r2d::draw_text(rx + CraftPanel::kRowW - 28, ry + 3, key,
                             font, ready ? r2d::rgba(174, 222, 145)
                                        : r2d::rgba(132, 140, 143));
      }
      (void)r2d::draw_text(rx + 36, ry + 18,
                           ready ? "Ready" : "Missing items", font,
                           ready ? r2d::rgba(165, 211, 143)
                                 : r2d::rgba(145, 151, 153));
    }
    (void)r2d::draw_text(x + 24, y + panel_h - 30,
                         "Click a recipe or F1-F12  |  C to close",
                         font, theme::text_muted());
  }
}

}  // namespace voxel::menu_ui
