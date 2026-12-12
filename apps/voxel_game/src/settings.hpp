#pragma once

namespace voxel {

// Headless per-world overrides. UI layout stays in settings_menu.hpp.
struct Settings {
  float mouse_sensitivity = 0.0025f;
  float fov_degrees = 70.0f;
  float render_distance = 260.0f;
};

}  // namespace voxel
