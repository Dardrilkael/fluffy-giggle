#pragma once

// Voxel-game settings semantics stay local; ws::ui supplies only the
// reusable slider geometry and mapping math.
#include <algorithm>
#include <array>
#include <cstddef>

#include <ws/ui/layout.hpp>

#include "settings.hpp"

namespace voxel::settings_menu {

inline constexpr int kSliderCount = 3;
inline constexpr int kControlCount = 10;
inline constexpr float kPanelWidth = 560.0f;
inline constexpr float kPanelHeight = 390.0f;
inline constexpr float kSliderWidth = 456.0f;
inline constexpr float kSliderHeight = 14.0f;
inline constexpr float kSliderTop = 110.0f;
inline constexpr float kSliderStep = 72.0f;
inline constexpr float kLanguageTop = 306.0f;
inline constexpr float kLanguageHeight = 36.0f;

enum Control : int {
  mouse_sensitivity = 0,
  field_of_view = 1,
  render_distance = 2,
  language = 3,
  ui_scale = 4,
  color_palette = 5,
  captions = 6,
  reduced_motion = 7,
  toggle_mining = 8,
  toggle_sprint = 9,
};

using voxel::Settings;
using Rect = ws::ui::layout::Rect;

struct Slider {
  Rect bounds{};
  float minimum = 0.0f;
  float maximum = 1.0f;
  int index = -1;
};

struct Navigation {
  int focus = 0;
  int scroll = 0;
};

[[nodiscard]] constexpr float panel_width(float frame_w) noexcept {
  return std::min(kPanelWidth, std::max(280.0f, frame_w - 16.0f));
}
[[nodiscard]] constexpr float panel_height(float frame_h) noexcept {
  // One compact row plus its header and footer is the smallest coherent
  // panel. On shorter logical frames it extends beyond the frame rather
  // than painting a row through the footer; scrolling still reaches all rows.
  return std::min(kPanelHeight, std::max(176.0f, frame_h - 16.0f));
}
[[nodiscard]] constexpr Rect panel(float frame_w, float frame_h) noexcept {
  const float w = panel_width(frame_w), h = panel_height(frame_h);
  return {(frame_w - w) * 0.5f, (frame_h - h) * 0.5f, w, h};
}
[[nodiscard]] constexpr float content_top(float /*frame_h*/) noexcept {
  // Slider labels/cards occupy 44 pixels above the track; keeping this
  // offset in compact panels prevents the first card entering the header.
  return kSliderTop;
}
[[nodiscard]] constexpr int visible_count(float frame_h) noexcept {
  // Reserve the footer, then account for the final row's own height. Merely
  // dividing the remaining span by the step lets one extra row cross it.
  constexpr float footer_and_last_row = 28.0f + kLanguageHeight;
  const int available = static_cast<int>(
      (panel_height(frame_h) - content_top(frame_h) - footer_and_last_row) /
      kSliderStep);
  return std::clamp(available + 1, 1, 4);
}
[[nodiscard]] constexpr int max_scroll(float frame_h) noexcept {
  return kControlCount - visible_count(frame_h);
}

// Keeps keyboard focus and its scroll window in agreement. A compact panel
// can expose every option without laying controls beyond its bounds.
constexpr void normalize(Navigation& navigation, float frame_h) noexcept {
  navigation.focus = std::clamp(navigation.focus, 0, kControlCount - 1);
  navigation.scroll = std::clamp(navigation.scroll, 0, max_scroll(frame_h));
  if (navigation.focus < navigation.scroll) {
    navigation.scroll = navigation.focus;
  } else if (navigation.focus >= navigation.scroll + visible_count(frame_h)) {
    navigation.scroll = navigation.focus - visible_count(frame_h) + 1;
  }
}
constexpr void move_focus(Navigation& navigation, int delta,
                          float frame_h) noexcept {
  navigation.focus = (navigation.focus + delta + kControlCount) % kControlCount;
  normalize(navigation, frame_h);
}
constexpr void scroll(Navigation& navigation, int delta,
                      float frame_h) noexcept {
  navigation.scroll = std::clamp(navigation.scroll + delta, 0,
                                 max_scroll(frame_h));
  navigation.focus = std::clamp(navigation.focus, navigation.scroll,
                                navigation.scroll + visible_count(frame_h) - 1);
}

[[nodiscard]] constexpr Rect control_bounds(float frame_w, float frame_h,
                                            int index, int scroll = 0) noexcept {
  const Rect p = panel(frame_w, frame_h);
  const int slot = index - scroll;
  const float width = std::max(80.0f, p.w - 104.0f);
  return {p.x + 52.0f,
          p.y + content_top(frame_h) + static_cast<float>(slot) * kSliderStep,
          width, index < kSliderCount ? kSliderHeight : kLanguageHeight};
}

[[nodiscard]] constexpr bool control_visible(float frame_h, int index,
                                             int scroll) noexcept {
  return index >= scroll && index < scroll + visible_count(frame_h);
}

[[nodiscard]] constexpr std::array<Slider, kSliderCount> layout(
    float frame_w, float frame_h) noexcept {
  constexpr float min_values[kSliderCount] = {0.0005f, 60.0f, 32.0f};
  constexpr float max_values[kSliderCount] = {0.0060f, 110.0f, 256.0f};
  std::array<Slider, kSliderCount> out{};
  for (int i = 0; i < kSliderCount; ++i) {
    out[static_cast<std::size_t>(i)] = {
        control_bounds(frame_w, frame_h, i), min_values[i], max_values[i], i};
  }
  return out;
}

[[nodiscard]] constexpr Rect language_control(float frame_w,
                                               float frame_h) noexcept {
  return control_bounds(frame_w, frame_h, language);
}

[[nodiscard]] constexpr int selected(float frame_w, float frame_h, float x,
                                     float y, int scroll = 0) noexcept {
  for (int i = 0; i < kSliderCount; ++i) {
    if (!control_visible(frame_h, i, scroll)) continue;
    const Rect bounds = control_bounds(frame_w, frame_h, i, scroll);
    const Rect expanded{bounds.x, bounds.y - 12.0f, bounds.w,
                        bounds.h + 24.0f};
    if (ws::ui::layout::hit(expanded, x, y)) return i;
  }
  return -1;
}

[[nodiscard]] constexpr int selected_control(float frame_w, float frame_h,
                                             float x, float y,
                                             int scroll = 0) noexcept {
  for (int i = kSliderCount; i < kControlCount; ++i) {
    if (control_visible(frame_h, i, scroll) &&
        ws::ui::layout::hit(control_bounds(frame_w, frame_h, i, scroll), x, y)) {
      return i;
    }
  }
  return selected(frame_w, frame_h, x, y, scroll);
}

[[nodiscard]] constexpr Rect scroll_up_control(float frame_w,
                                                float frame_h) noexcept {
  const Rect p = panel(frame_w, frame_h);
  return {p.x + p.w - 32.0f, p.y + 66.0f, 20.0f, 22.0f};
}
[[nodiscard]] constexpr Rect scroll_down_control(float frame_w,
                                                  float frame_h) noexcept {
  const Rect p = panel(frame_w, frame_h);
  return {p.x + p.w - 32.0f, p.y + p.h - 52.0f, 20.0f, 22.0f};
}

[[nodiscard]] constexpr float value_from_x(const Slider& slider,
                                           float x) noexcept {
  return ws::ui::layout::settings::value_from_x(
      slider.bounds, slider.minimum, slider.maximum, x);
}

// Keyboard adjustment and non-slider activation share one bounded mutation
// path, so the visible value and the persisted value cannot diverge.
constexpr void adjust(Settings& settings, int control, int direction) noexcept {
  const float sign = direction < 0 ? -1.0f : 1.0f;
  switch (control) {
    case mouse_sensitivity:
      settings.mouse_sensitivity = std::clamp(
          settings.mouse_sensitivity + sign * 0.0001f, 0.0005f, 0.0060f);
      break;
    case field_of_view:
      settings.fov_degrees = std::clamp(settings.fov_degrees + sign, 60.0f,
                                        110.0f);
      break;
    case render_distance:
      settings.render_distance = std::clamp(settings.render_distance +
                                                sign * 8.0f, 32.0f, 256.0f);
      break;
    case language:
      settings.language = settings.language == voxel::Language::english
                              ? voxel::Language::portuguese_brazil
                              : voxel::Language::english;
      break;
    case ui_scale:
      settings.ui_scale = std::clamp(settings.ui_scale + sign * 0.25f,
                                     0.75f, 2.0f);
      break;
    case color_palette:
      settings.color_palette =
          settings.color_palette == voxel::ColorPalette::standard
              ? voxel::ColorPalette::colorblind_safe
              : voxel::ColorPalette::standard;
      break;
    case captions: settings.captions = !settings.captions; break;
    case reduced_motion:
      settings.reduced_motion = !settings.reduced_motion;
      break;
    case toggle_mining:
      settings.toggle_mining = !settings.toggle_mining;
      break;
    case toggle_sprint:
      settings.toggle_sprint = !settings.toggle_sprint;
      break;
    default: break;
  }
}

}  // namespace voxel::settings_menu
