#pragma once

// Minecraft/Luanti-inspired block-game UI primitives. These are deliberately
// app-local: ws::ui remains a neutral renderer and receives only draw calls.
#include <ws/ui/renderer2d.hpp>

namespace voxel::ui_theme {
namespace r2d = ws::ui::r2d;

enum class ButtonTone { primary, secondary, quiet, danger };

// Classic voxel-game inventory palette: stone gray panels, black outlines,
// recessed slots, pale bevels and a restrained blue selection accent.
[[nodiscard]] inline auto overlay() noexcept {
  return r2d::rgba(0, 0, 0, 132);
}
[[nodiscard]] inline auto panel_shadow() noexcept {
  return r2d::rgba(0, 0, 0, 190);
}
[[nodiscard]] inline auto panel() noexcept {
  return r2d::rgba(198, 198, 198, 255);
}
[[nodiscard]] inline auto panel_header() noexcept {
  return r2d::rgba(181, 181, 181, 255);
}
[[nodiscard]] inline auto panel_inset() noexcept {
  return r2d::rgba(67, 67, 67, 255);
}
[[nodiscard]] inline auto surface() noexcept {
  return r2d::rgba(139, 139, 139, 255);
}
[[nodiscard]] inline auto border() noexcept {
  return r2d::rgba(35, 35, 35, 255);
}
[[nodiscard]] inline auto divider() noexcept {
  return r2d::rgba(88, 88, 88, 255);
}
[[nodiscard]] inline auto accent() noexcept {
  return r2d::rgba(76, 112, 166, 255);
}
[[nodiscard]] inline auto accent_bright() noexcept {
  return r2d::rgba(255, 255, 255, 255);
}
[[nodiscard]] inline auto text_primary() noexcept {
  return r2d::rgba(35, 35, 35, 255);
}
[[nodiscard]] inline auto text_secondary() noexcept {
  return r2d::rgba(68, 68, 68, 255);
}
[[nodiscard]] inline auto text_muted() noexcept {
  return r2d::rgba(92, 92, 92, 255);
}
[[nodiscard]] inline auto warning() noexcept {
  return r2d::rgba(190, 128, 45, 255);
}
[[nodiscard]] inline auto danger() noexcept {
  return r2d::rgba(154, 62, 55, 255);
}

[[nodiscard]] inline auto button_fill(ButtonTone tone, bool hovered,
                                      bool disabled) noexcept {
  if (disabled) return r2d::rgba(153, 153, 153, 255);
  switch (tone) {
    case ButtonTone::primary:
      return hovered ? r2d::rgba(215, 226, 240, 255)
                     : r2d::rgba(190, 207, 230, 255);
    case ButtonTone::danger:
      return hovered ? r2d::rgba(220, 172, 165, 255)
                     : r2d::rgba(193, 143, 136, 255);
    case ButtonTone::quiet:
      return hovered ? r2d::rgba(220, 220, 220, 255)
                     : r2d::rgba(181, 181, 181, 255);
    case ButtonTone::secondary:
    default:
      return hovered ? r2d::rgba(232, 232, 232, 255)
                     : r2d::rgba(198, 198, 198, 255);
  }
}

[[nodiscard]] inline auto button_text(bool disabled) noexcept {
  return disabled ? r2d::rgba(105, 105, 105, 255) : text_primary();
}

// A square, beveled inventory/menu frame. The 1-2 px edges intentionally
// stay crisp at native UI scale instead of using rounded-card geometry.
inline void draw_panel(float x, float y, float w, float h) noexcept {
  if (w <= 8.0f || h <= 8.0f) return;
  r2d::draw_quad(x + 4.0f, y + 5.0f, w, h, panel_shadow());
  r2d::draw_quad(x, y, w, h, border());
  r2d::draw_quad(x + 2.0f, y + 2.0f, w - 4.0f, h - 4.0f, panel());
  r2d::draw_quad(x + 2.0f, y + 2.0f, w - 4.0f, 2.0f,
                 r2d::rgba(255, 255, 255, 255));
  r2d::draw_quad(x + 2.0f, y + 2.0f, 2.0f, h - 4.0f,
                 r2d::rgba(255, 255, 255, 255));
  r2d::draw_quad(x + 2.0f, y + h - 4.0f, w - 4.0f, 2.0f,
                 r2d::rgba(85, 85, 85, 255));
  r2d::draw_quad(x + w - 4.0f, y + 2.0f, 2.0f, h - 4.0f,
                 r2d::rgba(85, 85, 85, 255));
}

inline void draw_button(float x, float y, float w, float h, ButtonTone tone,
                        bool hovered, bool disabled) noexcept {
  if (w <= 4.0f || h <= 4.0f) return;
  r2d::draw_quad(x, y + 2.0f, w, h, panel_shadow());
  r2d::draw_quad(x, y, w, h, border());
  r2d::draw_quad(x + 1.0f, y + 1.0f, w - 2.0f, h - 2.0f,
                 button_fill(tone, hovered, disabled));
  r2d::draw_quad(x + 2.0f, y + 2.0f, w - 4.0f, 2.0f,
                 disabled ? r2d::rgba(184, 184, 184, 255)
                          : r2d::rgba(255, 255, 255, 255));
  r2d::draw_quad(x + 2.0f, y + 2.0f, 2.0f, h - 4.0f,
                 disabled ? r2d::rgba(184, 184, 184, 255)
                          : r2d::rgba(255, 255, 255, 255));
  r2d::draw_quad(x + 2.0f, y + h - 4.0f, w - 4.0f, 2.0f,
                 r2d::rgba(76, 76, 76, 255));
  r2d::draw_quad(x + w - 4.0f, y + 2.0f, 2.0f, h - 4.0f,
                 r2d::rgba(76, 76, 76, 255));
}

inline void draw_slot(float x, float y, float w, float h, bool selected,
                      bool hovered) noexcept {
  if (w <= 4.0f || h <= 4.0f) return;
  if (selected) {
    r2d::draw_quad(x - 2.0f, y - 2.0f, w + 4.0f, h + 4.0f,
                   r2d::rgba(255, 255, 255, 255));
  }
  r2d::draw_quad(x, y, w, h, border());
  r2d::draw_quad(x + 1.0f, y + 1.0f, w - 2.0f, h - 2.0f,
                 selected ? accent() : surface());
  r2d::draw_quad(x + 1.0f, y + 1.0f, w - 2.0f, 2.0f,
                 r2d::rgba(58, 58, 58, 255));
  r2d::draw_quad(x + 1.0f, y + 1.0f, 2.0f, h - 2.0f,
                 r2d::rgba(58, 58, 58, 255));
  r2d::draw_quad(x + 1.0f, y + h - 3.0f, w - 2.0f, 2.0f,
                 r2d::rgba(230, 230, 230, 255));
  r2d::draw_quad(x + w - 3.0f, y + 1.0f, 2.0f, h - 2.0f,
                 r2d::rgba(230, 230, 230, 255));
  if (hovered && !selected) {
    r2d::draw_quad(x + 3.0f, y + 3.0f, w - 6.0f, h - 6.0f,
                   r2d::rgba(255, 255, 255, 48));
  }
}

// The gameplay hotbar has a dark translucent body, unlike the bright
// inventory's stone slots. The selected item receives Minecraft-like white
// framing while the other slots remain recessed and unobtrusive.
inline void draw_hotbar_slot(float x, float y, float size,
                             bool selected) noexcept {
  if (selected) {
    r2d::draw_quad(x - 2.0f, y - 2.0f, size + 4.0f, size + 4.0f,
                   r2d::rgba(255, 255, 255, 255));
  }
  r2d::draw_quad(x, y, size, size, r2d::rgba(12, 12, 12, 224));
  r2d::draw_quad(x + 2.0f, y + 2.0f, size - 4.0f, size - 4.0f,
                 selected ? r2d::rgba(106, 106, 106, 232)
                          : r2d::rgba(62, 62, 62, 218));
  r2d::draw_quad(x + 2.0f, y + 2.0f, size - 4.0f, 2.0f,
                 r2d::rgba(35, 35, 35, 255));
  r2d::draw_quad(x + 2.0f, y + 2.0f, 2.0f, size - 4.0f,
                 r2d::rgba(35, 35, 35, 255));
  r2d::draw_quad(x + 2.0f, y + size - 4.0f, size - 4.0f, 2.0f,
                 r2d::rgba(150, 150, 150, 255));
  r2d::draw_quad(x + size - 4.0f, y + 2.0f, 2.0f, size - 4.0f,
                 r2d::rgba(150, 150, 150, 255));
}

}  // namespace voxel::ui_theme
