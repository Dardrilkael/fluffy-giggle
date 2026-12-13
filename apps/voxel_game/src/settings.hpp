#pragma once

#include <cstdint>

namespace voxel {

enum class Language : std::uint8_t {
  english,
  portuguese_brazil,
};

enum class ColorPalette : std::uint8_t {
  standard,
  colorblind_safe,
};

// Headless per-world overrides. UI layout stays in settings_menu.hpp.
struct Settings {
  float mouse_sensitivity = 0.0025f;
  float fov_degrees = 70.0f;
  float render_distance = 260.0f;
  Language language = Language::english;
  float ui_scale = 1.0f;
  ColorPalette color_palette = ColorPalette::standard;
  bool captions = false;
  bool reduced_motion = false;
  bool toggle_mining = false;
  bool toggle_sprint = false;
};

}  // namespace voxel
