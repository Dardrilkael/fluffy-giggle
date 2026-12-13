#include "localized_font.hpp"

#include <cstddef>

#include <ws/core/log.hpp>

#include "voxel_strings.hpp"

namespace voxel {

void prepare_localized_font(ws::ui::r2d::Font& font) {
  if (font.empty()) return;
  for (const strings::Locale locale : strings::kLocales) {
    for (std::size_t i = 0; i < strings::kCount; ++i) {
      (void)ws::ui::r2d::font_request_text(
          font, strings::get(locale, static_cast<strings::Id>(i)));
    }
  }
  while (ws::ui::r2d::font_bake_pending(font, 64) != 0) {}
}

ws::ui::r2d::Font load_hud_font() {
  auto font = ws::ui::r2d::load_default_font(
      16.0f, ws::ui::r2d::FontBakeOptions::dark_chrome());
  if (font.empty()) return font;
  (void)add_localized_font_face(font);
  prepare_localized_font(font);
  return font;
}

bool add_localized_font_face(ws::ui::r2d::Font& font) {
#if defined(__ANDROID__)
  constexpr const char* paths[] = {"/system/fonts/Roboto-Regular.ttf"};
#elif defined(_WIN32)
  constexpr const char* paths[] = {"C:/Windows/Fonts/segoeui.ttf",
                                   "C:/Windows/Fonts/arial.ttf"};
#else
  constexpr const char* paths[] = {
      "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
      "/usr/share/fonts/truetype/liberation2/LiberationSans-Regular.ttf",
      "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf"};
#endif
  for (const char* path : paths) {
    if (ws::ui::r2d::font_add_face(font, path, 0)) return true;
  }
  ws::core::warn("voxel: no platform font face; accented text may use fallback boxes");
  return false;
}

}  // namespace voxel
