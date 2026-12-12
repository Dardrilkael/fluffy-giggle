#pragma once

// Shared, intentionally restrained visual tokens for the voxel game's 2D UI.
// Keep these app-local: the generic ws::ui renderer should not gain a game theme.
#include <ws/ui/renderer2d.hpp>

namespace voxel::ui_theme {
namespace r2d = ws::ui::r2d;

enum class ButtonTone { primary, secondary, quiet, danger };

[[nodiscard]] inline auto overlay() noexcept {
  return r2d::rgba(7, 10, 13, 174);
}
[[nodiscard]] inline auto panel_shadow() noexcept {
  return r2d::rgba(0, 0, 0, 118);
}
[[nodiscard]] inline auto panel() noexcept {
  return r2d::rgba(23, 30, 31, 250);
}
[[nodiscard]] inline auto panel_header() noexcept {
  return r2d::rgba(37, 51, 45, 255);
}
[[nodiscard]] inline auto panel_inset() noexcept {
  return r2d::rgba(15, 21, 22, 255);
}
[[nodiscard]] inline auto surface() noexcept {
  return r2d::rgba(34, 43, 42, 255);
}
[[nodiscard]] inline auto border() noexcept {
  return r2d::rgba(76, 91, 79, 255);
}
[[nodiscard]] inline auto divider() noexcept {
  return r2d::rgba(91, 112, 82, 210);
}
[[nodiscard]] inline auto accent() noexcept {
  return r2d::rgba(115, 148, 78, 255);
}
[[nodiscard]] inline auto accent_bright() noexcept {
  return r2d::rgba(166, 194, 112, 255);
}
[[nodiscard]] inline auto text_primary() noexcept {
  return r2d::rgba(239, 242, 226, 255);
}
[[nodiscard]] inline auto text_secondary() noexcept {
  return r2d::rgba(184, 194, 176, 255);
}
[[nodiscard]] inline auto text_muted() noexcept {
  return r2d::rgba(139, 151, 143, 255);
}
[[nodiscard]] inline auto warning() noexcept {
  return r2d::rgba(190, 113, 76, 255);
}
[[nodiscard]] inline auto danger() noexcept {
  return r2d::rgba(164, 80, 65, 255);
}

[[nodiscard]] inline auto button_fill(ButtonTone tone, bool hovered,
                                      bool disabled) noexcept {
  if (disabled) return r2d::rgba(37, 43, 43, 190);
  switch (tone) {
    case ButtonTone::primary:
      return hovered ? r2d::rgba(132, 164, 91, 255)
                     : r2d::rgba(78, 108, 59, 255);
    case ButtonTone::danger:
      return hovered ? r2d::rgba(139, 76, 62, 255)
                     : r2d::rgba(94, 54, 47, 255);
    case ButtonTone::quiet:
      return hovered ? r2d::rgba(57, 69, 63, 255)
                     : r2d::rgba(30, 39, 39, 255);
    case ButtonTone::secondary:
    default:
      return hovered ? r2d::rgba(68, 84, 70, 255)
                     : r2d::rgba(44, 56, 49, 255);
  }
}

[[nodiscard]] inline auto button_text(bool disabled) noexcept {
  return disabled ? r2d::rgba(129, 139, 132, 255) : text_primary();
}

}  // namespace voxel::ui_theme
