#pragma once

#include <cstdint>

namespace voxel {

enum class Language : std::uint8_t {
  english,
  portuguese_brazil,
};

// Headless per-world overrides. UI layout stays in settings_menu.hpp.
struct Settings {
  float mouse_sensitivity = 0.0025f;
  float fov_degrees = 70.0f;
  float render_distance = 260.0f;
  Language language = Language::english;
};

}  // namespace voxel
