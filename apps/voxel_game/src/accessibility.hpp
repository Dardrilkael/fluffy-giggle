#pragma once

// App-owned accessibility transforms. The 3D scene stays in framebuffer
// pixels; only 2D blocks and their pointer coordinates use this view.
#include <algorithm>
#include <cmath>

#include <ws/ui/renderer2d.hpp>

namespace voxel::accessibility {

inline constexpr float kMinUiScale = 0.75f;
inline constexpr float kMaxUiScale = 2.0f;

[[nodiscard]] constexpr float sanitize_ui_scale(float value) noexcept {
  return std::isfinite(value)
             ? std::clamp(value, kMinUiScale, kMaxUiScale)
             : 1.0f;
}

struct UiView {
  float scale = 1.0f;
  float width = 0.0f;
  float height = 0.0f;

  [[nodiscard]] constexpr ws::ui::r2d::Camera2D camera() const noexcept {
    return {width * 0.5f, height * 0.5f, 0.0f, scale};
  }
  [[nodiscard]] constexpr float pointer_x(float framebuffer_x) const noexcept {
    return framebuffer_x / scale;
  }
  [[nodiscard]] constexpr float pointer_y(float framebuffer_y) const noexcept {
    return framebuffer_y / scale;
  }
};

[[nodiscard]] constexpr UiView ui_view(float framebuffer_width,
                                       float framebuffer_height,
                                       float requested_scale) noexcept {
  const float scale = sanitize_ui_scale(requested_scale);
  return {scale, framebuffer_width / scale, framebuffer_height / scale};
}

// Reduced motion freezes decorative crack animation without changing the
// mining clock or its functional progress readout.
[[nodiscard]] constexpr int presented_crack_stage(int generated_stage,
                                                   bool reduced_motion) noexcept {
  return reduced_motion && generated_stage >= 0 ? 0 : generated_stage;
}

}  // namespace voxel::accessibility
