// apps/voxel_game - ui_theme.hpp: the voxel game's UI design system.
//
// "Slate & Moss": deep slate panels in a chunky stone frame, recessed slot
// wells, moss-green primary actions, gold headings and cream text with a
// one-pixel drop shadow. Headings and the title logo are built from a 5x7
// block font drawn out of quads, so the whole look needs no art assets.
//
// Everything here is app-local drawing over r2d: ws::ui stays a neutral
// renderer and only ever receives quads and glyph runs. Nothing in this
// header owns layout or hit-testing - menus.hpp/hud.hpp own the geometry and
// call these helpers with the exact rectangles they hit-test against.
#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <string>

#include <ws/ui/renderer2d.hpp>

#include "settings.hpp"

namespace voxel::ui_theme {
namespace r2d = ws::ui::r2d;

using Color = std::uint32_t;
using Font = r2d::Font;

enum class ButtonTone { primary, secondary, quiet, danger };

// --- colour helpers -------------------------------------------------------------

[[nodiscard]] constexpr int clamp_channel(int v) noexcept {
  return v < 0 ? 0 : (v > 255 ? 255 : v);
}
[[nodiscard]] constexpr Color rgb(int r, int g, int b, int a = 255) noexcept {
  return r2d::rgba(static_cast<std::uint8_t>(clamp_channel(r)),
                   static_cast<std::uint8_t>(clamp_channel(g)),
                   static_cast<std::uint8_t>(clamp_channel(b)),
                   static_cast<std::uint8_t>(clamp_channel(a)));
}
[[nodiscard]] constexpr int red(Color c) noexcept {
  return static_cast<int>((c >> 24) & 0xFFu);
}
[[nodiscard]] constexpr int green(Color c) noexcept {
  return static_cast<int>((c >> 16) & 0xFFu);
}
[[nodiscard]] constexpr int blue(Color c) noexcept {
  return static_cast<int>((c >> 8) & 0xFFu);
}
[[nodiscard]] constexpr int alpha(Color c) noexcept {
  return static_cast<int>(c & 0xFFu);
}
[[nodiscard]] constexpr Color with_alpha(Color c, int a) noexcept {
  return rgb(red(c), green(c), blue(c), a);
}
// Adds `delta` to the colour channels (alpha untouched).
[[nodiscard]] constexpr Color shade(Color c, int delta) noexcept {
  return rgb(red(c) + delta, green(c) + delta, blue(c) + delta, alpha(c));
}
[[nodiscard]] constexpr Color mix(Color a, Color b, float t) noexcept {
  const float k = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
  const auto lerp = [k](int x, int y) {
    return static_cast<int>(static_cast<float>(x) +
                            static_cast<float>(y - x) * k + 0.5f);
  };
  return rgb(lerp(red(a), red(b)), lerp(green(a), green(b)),
             lerp(blue(a), blue(b)), lerp(alpha(a), alpha(b)));
}

// Scales the alpha channel by `k` (0..1); colour channels untouched.
[[nodiscard]] constexpr Color fade(Color c, float k) noexcept {
  const float f = k < 0.0f ? 0.0f : (k > 1.0f ? 1.0f : k);
  return rgb(red(c), green(c), blue(c),
             static_cast<int>(static_cast<float>(alpha(c)) * f + 0.5f));
}

// --- animation clock -------------------------------------------------------------
// Decorative menu polish only. The app owns this owner-thread-only setting,
// just like the palette; reduced motion pins every consumer to one static pose.
inline bool reduced_motion_enabled = false;
inline void apply_reduced_motion(bool reduced) noexcept {
  reduced_motion_enabled = reduced;
}

[[nodiscard]] inline double animation_seconds() noexcept {
  if (reduced_motion_enabled) return 0.0;
  static const auto start = std::chrono::steady_clock::now();
  return std::chrono::duration<double>(std::chrono::steady_clock::now() -
                                       start)
      .count();
}

[[nodiscard]] inline float pulse_at(double seconds, float hz) noexcept {
  const double phase = seconds * static_cast<double>(hz) * 6.283185307179586;
  return static_cast<float>(0.5 - 0.5 * std::cos(phase));
}

// A smooth 0 -> 1 -> 0 oscillation at `hz` cycles per second.
[[nodiscard]] inline float pulse(float hz) noexcept {
  return reduced_motion_enabled ? 0.0f : pulse_at(animation_seconds(), hz);
}

// --- palette ---------------------------------------------------------------------

struct ThemePalette {
  Color text_dim;
  Color text_muted;
  Color gold;
  Color gold_deep;
  Color moss;
  Color moss_light;
  Color moss_dark;
  Color red;
  Color red_dark;
  Color target_outline;
  Color crack_overlay;
  Color mining_progress;
};

[[nodiscard]] constexpr ThemePalette palette_for(ColorPalette choice) noexcept {
  return choice == ColorPalette::colorblind_safe
      ? ThemePalette{rgb(198, 207, 221), rgb(174, 185, 204),
                     rgb(240, 228, 66), rgb(86, 180, 233),
                     rgb(86, 180, 233), rgb(153, 220, 255),
                     rgb(0, 90, 140), rgb(240, 145, 130),
                     rgb(150, 60, 60), rgb(240, 228, 66),
                     rgb(86, 180, 233), rgb(86, 180, 233)}
      : ThemePalette{rgb(164, 170, 186), rgb(116, 122, 140),
                     rgb(255, 208, 96), rgb(214, 150, 40),
                     rgb(98, 172, 80), rgb(160, 222, 122),
                     rgb(48, 100, 46), rgb(222, 88, 76),
                     rgb(120, 40, 38), rgb(255, 222, 118),
                     rgb(255, 255, 255), rgb(232, 170, 48)};
}

inline constexpr Color kInk = rgb(9, 10, 14);
inline constexpr Color kSlate900 = rgb(20, 22, 29);
inline constexpr Color kSlate800 = rgb(29, 32, 41);
inline constexpr Color kSlate700 = rgb(40, 44, 57);
inline constexpr Color kSlate600 = rgb(56, 61, 77);
inline constexpr Color kSlate500 = rgb(74, 80, 99);
inline constexpr Color kStoneLight = rgb(164, 168, 180);
inline constexpr Color kStoneMid = rgb(112, 116, 130);
inline constexpr Color kStoneDark = rgb(66, 69, 82);
inline constexpr Color kCream = rgb(248, 242, 224);
inline constexpr Color kText = rgb(236, 238, 244);
inline Color kTextDim = palette_for(ColorPalette::standard).text_dim;
inline Color kTextMuted = palette_for(ColorPalette::standard).text_muted;
inline Color kGold = palette_for(ColorPalette::standard).gold;
inline Color kGoldDeep = palette_for(ColorPalette::standard).gold_deep;
inline Color kMoss = palette_for(ColorPalette::standard).moss;
inline Color kMossLight = palette_for(ColorPalette::standard).moss_light;
inline Color kMossDark = palette_for(ColorPalette::standard).moss_dark;
inline Color kRed = palette_for(ColorPalette::standard).red;
inline Color kRedDark = palette_for(ColorPalette::standard).red_dark;
inline constexpr Color kShadowText = rgb(0, 0, 0, 170);

// The app applies this once when settings change and after session adoption.
// The renderer is owner-thread-only; tests restore the previous choice.
inline ColorPalette active_palette = ColorPalette::standard;
inline void apply_palette(ColorPalette choice) noexcept {
  active_palette = choice;
  const ThemePalette p = palette_for(choice);
  kTextDim = p.text_dim;
  kTextMuted = p.text_muted;
  kGold = p.gold;
  kGoldDeep = p.gold_deep;
  kMoss = p.moss;
  kMossLight = p.moss_light;
  kMossDark = p.moss_dark;
  kRed = p.red;
  kRedDark = p.red_dark;
}

[[nodiscard]] inline double relative_luminance(Color color) noexcept {
  const auto linear = [](int channel) {
    const double srgb = static_cast<double>(channel) / 255.0;
    return srgb <= 0.04045 ? srgb / 12.92
                           : std::pow((srgb + 0.055) / 1.055, 2.4);
  };
  return 0.2126 * linear(red(color)) + 0.7152 * linear(green(color)) +
         0.0722 * linear(blue(color));
}
[[nodiscard]] inline double contrast_ratio(Color first, Color second) noexcept {
  const double a = relative_luminance(first), b = relative_luminance(second);
  return (std::max(a, b) + 0.05) / (std::min(a, b) + 0.05);
}

// --- tiny deterministic hash (backdrops, stone speckle) -----------------------------

[[nodiscard]] constexpr std::uint32_t hash2(int x, int y) noexcept {
  std::uint32_t h = static_cast<std::uint32_t>(x) * 374761393u +
                    static_cast<std::uint32_t>(y) * 668265263u;
  h = (h ^ (h >> 13)) * 1274126177u;
  return h ^ (h >> 16);
}

// --- raw primitives -----------------------------------------------------------------

inline void rect(float x, float y, float w, float h, Color c) noexcept {
  if (w <= 0.0f || h <= 0.0f || alpha(c) == 0) return;
  r2d::draw_quad(x, y, w, h, c);
}

// A rectangle with its four corners cut by `n` pixels - the pixel-art
// "rounded" corner used by every frame, button and plate.
inline void notched(float x, float y, float w, float h, float n,
                    Color c) noexcept {
  if (w <= n * 2.0f || h <= n * 2.0f) {
    rect(x, y, w, h, c);
    return;
  }
  rect(x + n, y, w - n * 2.0f, h, c);
  rect(x, y + n, w, h - n * 2.0f, c);
}

// A vertical gradient drawn as stepped bands - hard bands read as pixel art
// and cost one quad per `step` pixels.
inline void vgradient(float x, float y, float w, float h, Color top,
                      Color bottom, float step = 4.0f) noexcept {
  if (w <= 0.0f || h <= 0.0f) return;
  const int bands = std::max(1, static_cast<int>(std::ceil(h / step)));
  for (int i = 0; i < bands; ++i) {
    const float t = bands == 1 ? 0.0f
                               : static_cast<float>(i) /
                                     static_cast<float>(bands - 1);
    const float y0 = y + static_cast<float>(i) * step;
    const float bh = std::min(step, y + h - y0);
    rect(x, y0, w, bh, mix(top, bottom, t));
  }
}

// --- text -----------------------------------------------------------------------------

[[nodiscard]] inline float text_width(const Font& font,
                                      const char* text) noexcept {
  return font.measure_text(text);
}

// Text with the classic one-pixel drop shadow; returns the advance.
inline float draw_label(const Font& font, float x, float y, const char* text,
                        Color color, Color shadow = kShadowText) noexcept {
  if (alpha(shadow) != 0) {
    (void)r2d::draw_text(x + 1.0f, y + 1.0f, text, font, shadow);
  }
  return r2d::draw_text(x, y, text, font, color);
}

inline void draw_label_centered(const Font& font, float x, float width,
                                float y, const char* text, Color color,
                                Color shadow = kShadowText) noexcept {
  const float w = font.measure_text(text);
  draw_label(font, x + (width - w) * 0.5f, y, text, color, shadow);
}

inline void draw_label_right(const Font& font, float right, float y,
                             const char* text, Color color,
                             Color shadow = kShadowText) noexcept {
  const float w = font.measure_text(text);
  draw_label(font, right - w, y, text, color, shadow);
}

// The top of a line box that vertically centres text inside [y, y + h).
[[nodiscard]] inline float centered_text_y(const Font& font, float y,
                                           float h) noexcept {
  return y + (h - font.line_height()) * 0.5f;
}

// Shortens `text` with "..." so it fits `max_width`. Cuts on UTF-8
// boundaries so a multi-byte name never turns into stray bytes.
[[nodiscard]] inline std::string ellipsize(const Font& font, const char* text,
                                           float max_width) {
  std::string s = text != nullptr ? text : "";
  if (font.measure_text(s.c_str()) <= max_width) return s;
  const float dots = font.measure_text("...");
  const auto pop_codepoint = [](std::string& v) {
    while (!v.empty() &&
           (static_cast<unsigned char>(v.back()) & 0xC0u) == 0x80u) {
      v.pop_back();
    }
    if (!v.empty()) v.pop_back();
  };
  while (!s.empty() && font.measure_text(s.c_str()) + dots > max_width) {
    pop_codepoint(s);
  }
  return s + "...";
}

// --- the 5x7 block font -----------------------------------------------------------------
// Headings and the logo. Uppercase letters, digits and a little punctuation;
// anything else advances blank. Rows are 5-bit masks, MSB = leftmost pixel.

struct PixelGlyph {
  char ch;
  std::array<std::uint8_t, 7> rows;
};

inline constexpr PixelGlyph kPixelGlyphs[] = {
    {'A', {0b01110, 0b10001, 0b10001, 0b11111, 0b10001, 0b10001, 0b10001}},
    {'B', {0b11110, 0b10001, 0b10001, 0b11110, 0b10001, 0b10001, 0b11110}},
    {'C', {0b01110, 0b10001, 0b10000, 0b10000, 0b10000, 0b10001, 0b01110}},
    {'D', {0b11110, 0b10001, 0b10001, 0b10001, 0b10001, 0b10001, 0b11110}},
    {'E', {0b11111, 0b10000, 0b10000, 0b11110, 0b10000, 0b10000, 0b11111}},
    {'F', {0b11111, 0b10000, 0b10000, 0b11110, 0b10000, 0b10000, 0b10000}},
    {'G', {0b01110, 0b10001, 0b10000, 0b10111, 0b10001, 0b10001, 0b01111}},
    {'H', {0b10001, 0b10001, 0b10001, 0b11111, 0b10001, 0b10001, 0b10001}},
    {'I', {0b01110, 0b00100, 0b00100, 0b00100, 0b00100, 0b00100, 0b01110}},
    {'J', {0b00111, 0b00010, 0b00010, 0b00010, 0b00010, 0b10010, 0b01100}},
    {'K', {0b10001, 0b10010, 0b10100, 0b11000, 0b10100, 0b10010, 0b10001}},
    {'L', {0b10000, 0b10000, 0b10000, 0b10000, 0b10000, 0b10000, 0b11111}},
    {'M', {0b10001, 0b11011, 0b10101, 0b10101, 0b10001, 0b10001, 0b10001}},
    {'N', {0b10001, 0b11001, 0b10101, 0b10011, 0b10001, 0b10001, 0b10001}},
    {'O', {0b01110, 0b10001, 0b10001, 0b10001, 0b10001, 0b10001, 0b01110}},
    {'P', {0b11110, 0b10001, 0b10001, 0b11110, 0b10000, 0b10000, 0b10000}},
    {'Q', {0b01110, 0b10001, 0b10001, 0b10001, 0b10101, 0b10010, 0b01101}},
    {'R', {0b11110, 0b10001, 0b10001, 0b11110, 0b10100, 0b10010, 0b10001}},
    {'S', {0b01111, 0b10000, 0b10000, 0b01110, 0b00001, 0b00001, 0b11110}},
    {'T', {0b11111, 0b00100, 0b00100, 0b00100, 0b00100, 0b00100, 0b00100}},
    {'U', {0b10001, 0b10001, 0b10001, 0b10001, 0b10001, 0b10001, 0b01110}},
    {'V', {0b10001, 0b10001, 0b10001, 0b10001, 0b10001, 0b01010, 0b00100}},
    {'W', {0b10001, 0b10001, 0b10001, 0b10101, 0b10101, 0b11011, 0b10001}},
    {'X', {0b10001, 0b10001, 0b01010, 0b00100, 0b01010, 0b10001, 0b10001}},
    {'Y', {0b10001, 0b10001, 0b01010, 0b00100, 0b00100, 0b00100, 0b00100}},
    {'Z', {0b11111, 0b00001, 0b00010, 0b00100, 0b01000, 0b10000, 0b11111}},
    {'0', {0b01110, 0b10001, 0b10011, 0b10101, 0b11001, 0b10001, 0b01110}},
    {'1', {0b00100, 0b01100, 0b00100, 0b00100, 0b00100, 0b00100, 0b01110}},
    {'2', {0b01110, 0b10001, 0b00001, 0b00010, 0b00100, 0b01000, 0b11111}},
    {'3', {0b11110, 0b00001, 0b00001, 0b01110, 0b00001, 0b00001, 0b11110}},
    {'4', {0b00010, 0b00110, 0b01010, 0b10010, 0b11111, 0b00010, 0b00010}},
    {'5', {0b11111, 0b10000, 0b11110, 0b00001, 0b00001, 0b10001, 0b01110}},
    {'6', {0b00110, 0b01000, 0b10000, 0b11110, 0b10001, 0b10001, 0b01110}},
    {'7', {0b11111, 0b00001, 0b00010, 0b00100, 0b01000, 0b01000, 0b01000}},
    {'8', {0b01110, 0b10001, 0b10001, 0b01110, 0b10001, 0b10001, 0b01110}},
    {'9', {0b01110, 0b10001, 0b10001, 0b01111, 0b00001, 0b00010, 0b01100}},
    {'-', {0b00000, 0b00000, 0b00000, 0b11111, 0b00000, 0b00000, 0b00000}},
    {'.', {0b00000, 0b00000, 0b00000, 0b00000, 0b00000, 0b01100, 0b01100}},
    {'/', {0b00001, 0b00010, 0b00010, 0b00100, 0b01000, 0b01000, 0b10000}},
    {':', {0b00000, 0b01100, 0b01100, 0b00000, 0b01100, 0b01100, 0b00000}},
    {'!', {0b00100, 0b00100, 0b00100, 0b00100, 0b00100, 0b00000, 0b00100}},
};

[[nodiscard]] inline const PixelGlyph* find_pixel_glyph(char ch) noexcept {
  if (ch >= 'a' && ch <= 'z') ch = static_cast<char>(ch - 'a' + 'A');
  for (const PixelGlyph& glyph : kPixelGlyphs) {
    if (glyph.ch == ch) return &glyph;
  }
  return nullptr;
}

// Localized headings use the real face stack whenever the pixel font cannot
// represent the complete UTF-8 string. Never advance once per UTF-8 byte.
[[nodiscard]] inline bool block_text_supports(const char* text) noexcept {
  if (text == nullptr) return false;
  for (const unsigned char* p =
           reinterpret_cast<const unsigned char*>(text);
       *p != 0; ++p) {
    if (*p != ' ' && find_pixel_glyph(static_cast<char>(*p)) == nullptr) {
      return false;
    }
  }
  return true;
}

// Width of `text` in block-font pixels at `scale` (1-pixel letter gap).
[[nodiscard]] inline float block_text_width(const char* text,
                                            float scale) noexcept {
  if (text == nullptr) return 0.0f;
  const std::size_t n = std::strlen(text);
  return n == 0 ? 0.0f : static_cast<float>(n * 6 - 1) * scale;
}

[[nodiscard]] inline float block_text_height(float scale) noexcept {
  return 7.0f * scale;
}

// Draws heading text from whole-pixel runs. A non-zero `shadow_offset` first
// draws the whole string once in `shadow`, offset diagonally.
inline void draw_block_text(float x, float y, float scale, const char* text,
                            Color color, Color shadow = 0,
                            float shadow_offset = 0.0f) noexcept {
  if (text == nullptr) return;
  const bool has_shadow = alpha(shadow) != 0 && shadow_offset > 0.0f;
  for (int pass = has_shadow ? 0 : 1; pass < 2; ++pass) {
    const float off = pass == 0 ? shadow_offset : 0.0f;
    const Color c = pass == 0 ? shadow : color;
    float pen = x + off;
    for (const char* p = text; *p != '\0'; ++p) {
      if (const PixelGlyph* g = find_pixel_glyph(*p)) {
        for (int row = 0; row < 7; ++row) {
          const unsigned bits = g->rows[static_cast<std::size_t>(row)];
          int col = 0;
          while (col < 5) {
            if (((bits >> (4 - col)) & 1u) == 0u) {
              ++col;
              continue;
            }
            int end = col;
            while (end + 1 < 5 && ((bits >> (4 - (end + 1))) & 1u) != 0u) {
              ++end;
            }
            rect(pen + static_cast<float>(col) * scale,
                 y + off + static_cast<float>(row) * scale,
                 static_cast<float>(end - col + 1) * scale, scale, c);
            col = end + 1;
          }
        }
      }
      pen += 6.0f * scale;
    }
  }
}

// The title logo: chunky stone letters, one beveled cube per lit pixel with
// a speckled texture and a deep extrusion shadow.
inline void draw_logo(float center_x, float y, float cell,
                      const char* text) noexcept {
  if (text == nullptr || cell < 3.0f) return;
  const float total = block_text_width(text, cell);
  const float x0 = std::floor(center_x - total * 0.5f);
  const float depth = std::max(2.0f, std::floor(cell * 0.45f));
  // A diagonal glint sweeps across the lit faces, then rests for a beat.
  const float span_cols = static_cast<float>(std::strlen(text) * 6 + 7);
  const float sweep = static_cast<float>(
                          std::fmod(animation_seconds() * 0.5, 2.6)) -
                      0.3f;
  for (int pass = 0; pass < 3; ++pass) {
    int letter = 0;
    for (const char* p = text; *p != '\0'; ++p, ++letter) {
      const PixelGlyph* g = find_pixel_glyph(*p);
      if (g == nullptr) continue;
      for (int row = 0; row < 7; ++row) {
        for (int col = 0; col < 5; ++col) {
          if (((g->rows[static_cast<std::size_t>(row)] >> (4 - col)) & 1u) ==
              0u) {
            continue;
          }
          const float px =
              x0 + static_cast<float>(letter * 6 + col) * cell;
          const float py = y + static_cast<float>(row) * cell;
          if (pass == 0) {  // ground shadow, well behind the letters
            rect(px + depth + 4.0f, py + depth + 7.0f, cell, cell,
                 rgb(0, 0, 0, 64));
          } else if (pass == 1) {  // extrusion
            rect(px + depth * 0.5f, py + depth, cell, cell, kInk);
            rect(px + depth, py + depth, cell, cell, kInk);
          } else {  // lit face
            const float t = static_cast<float>(row) / 6.0f;
            const Color face =
                mix(rgb(198, 202, 212), rgb(116, 120, 136), t);
            rect(px, py, cell, cell, kInk);
            rect(px + 1.0f, py + 1.0f, cell - 2.0f, cell - 2.0f, face);
            rect(px + 1.0f, py + 1.0f, cell - 2.0f, 2.0f,
                 rgb(255, 255, 255, 120));
            rect(px + 1.0f, py + 1.0f, 2.0f, cell - 2.0f,
                 rgb(255, 255, 255, 70));
            rect(px + 1.0f, py + cell - 3.0f, cell - 2.0f, 2.0f,
                 rgb(0, 0, 0, 70));
            rect(px + cell - 3.0f, py + 1.0f, 2.0f, cell - 2.0f,
                 rgb(0, 0, 0, 50));
            const std::uint32_t h = hash2(letter * 8 + col, row);
            if ((h & 3u) == 0u && cell >= 10.0f) {
              const float sx = px + 3.0f + static_cast<float>((h >> 4) %
                               static_cast<std::uint32_t>(cell - 8.0f));
              const float sy = py + 4.0f + static_cast<float>((h >> 9) %
                               static_cast<std::uint32_t>(cell - 9.0f));
              rect(sx, sy, 3.0f, 3.0f, shade(face, (h & 8u) ? 16 : -22));
            }
            const float diag = (static_cast<float>(letter * 6 + col) +
                                static_cast<float>(row) * 0.9f) /
                               (span_cols + 6.3f);
            const float d = std::fabs(diag - sweep);
            if (d < 0.07f) {
              rect(px + 1.0f, py + 1.0f, cell - 2.0f, cell - 2.0f,
                   rgb(255, 255, 255,
                       static_cast<int>((1.0f - d / 0.07f) * 96.0f)));
            }
          }
        }
      }
    }
  }
}

// --- panels ------------------------------------------------------------------------------

inline void draw_drop_shadow(float x, float y, float w, float h) noexcept {
  rect(x + 8.0f, y + 10.0f, w, h, rgb(0, 0, 0, 38));
  rect(x + 5.0f, y + 7.0f, w, h, rgb(0, 0, 0, 44));
  rect(x + 2.0f, y + 3.0f, w, h, rgb(0, 0, 0, 56));
}

// The main window frame: ink outline, a bevelled stone ring and a slate body.
// Content is laid out relative to the outer rectangle; the usable interior
// starts 6 px in.
inline void draw_frame(float x, float y, float w, float h) noexcept {
  if (w <= 16.0f || h <= 16.0f) return;
  draw_drop_shadow(x, y, w, h);
  notched(x, y, w, h, 2.0f, kInk);
  notched(x + 2.0f, y + 2.0f, w - 4.0f, h - 4.0f, 1.0f, kStoneMid);
  rect(x + 3.0f, y + 2.0f, w - 6.0f, 2.0f, kStoneLight);
  rect(x + 2.0f, y + 3.0f, 2.0f, h - 6.0f, kStoneLight);
  rect(x + 3.0f, y + h - 4.0f, w - 6.0f, 2.0f, kStoneDark);
  rect(x + w - 4.0f, y + 3.0f, 2.0f, h - 6.0f, kStoneDark);
  notched(x + 5.0f, y + 5.0f, w - 10.0f, h - 10.0f, 1.0f, kInk);
  vgradient(x + 6.0f, y + 6.0f, w - 12.0f, h - 12.0f, kSlate700, kSlate800,
            6.0f);
  rect(x + 6.0f, y + 6.0f, w - 12.0f, 1.0f, rgb(255, 255, 255, 24));

  // Chiselled stone: a deterministic speckle along the four rim edges.
  for (float sx = x + 8.0f; sx < x + w - 10.0f; sx += 11.0f) {
    const std::uint32_t hh = hash2(static_cast<int>(sx), static_cast<int>(y));
    if ((hh & 3u) == 0u) continue;
    const float jx = sx + static_cast<float>(hh % 5u);
    const Color top_speck =
        (hh & 8u) != 0u ? rgb(0, 0, 0, 44) : rgb(255, 255, 255, 40);
    rect(jx, y + 2.0f, 2.0f, 2.0f, top_speck);
    rect(jx, y + h - 4.0f, 2.0f, 2.0f,
         (hh & 16u) != 0u ? rgb(0, 0, 0, 52) : rgb(255, 255, 255, 26));
  }
  for (float sy = y + 8.0f; sy < y + h - 10.0f; sy += 11.0f) {
    const std::uint32_t hh = hash2(static_cast<int>(x), static_cast<int>(sy));
    if ((hh & 3u) == 0u) continue;
    const float jy = sy + static_cast<float>(hh % 5u);
    rect(x + 2.0f, jy, 2.0f, 2.0f,
         (hh & 8u) != 0u ? rgb(0, 0, 0, 44) : rgb(255, 255, 255, 40));
    rect(x + w - 4.0f, jy, 2.0f, 2.0f,
         (hh & 16u) != 0u ? rgb(0, 0, 0, 52) : rgb(255, 255, 255, 26));
  }
  // Gold corner brackets at the bottom corners (the header hides the top).
  const Color bracket = with_alpha(kGold, 84);
  rect(x + 9.0f, y + h - 10.0f, 9.0f, 1.0f, bracket);
  rect(x + 9.0f, y + h - 18.0f, 1.0f, 9.0f, bracket);
  rect(x + w - 18.0f, y + h - 10.0f, 9.0f, 1.0f, bracket);
  rect(x + w - 10.0f, y + h - 18.0f, 1.0f, 9.0f, bracket);
}

// A recessed content well (lists, cards, text fields).
inline void draw_inset(float x, float y, float w, float h,
                       Color fill = kSlate900) noexcept {
  if (w <= 4.0f || h <= 4.0f) return;
  rect(x, y, w, h, kInk);
  rect(x + 1.0f, y + 1.0f, w - 2.0f, h - 2.0f, fill);
  rect(x + 1.0f, y + 1.0f, w - 2.0f, 2.0f, rgb(0, 0, 0, 70));
  rect(x + 1.0f, y + h - 2.0f, w - 2.0f, 1.0f, rgb(255, 255, 255, 22));
  rect(x + w - 2.0f, y + 1.0f, 1.0f, h - 2.0f, rgb(255, 255, 255, 14));
}

// The frame's title strip: pixel heading where representable, real-font
// fallback for accented translations. Both paths stay inside the title strip.
inline void draw_panel_header(const Font& font, float x, float y, float w,
                              const char* title) {
  const float hx = x + 6.0f;
  const float hy = y + 6.0f;
  const float hw = w - 12.0f;
  constexpr float hh = 44.0f;
  vgradient(hx, hy, hw, hh, kSlate600, kSlate700, 4.0f);
  rect(hx, hy + hh - 2.0f, hw, 1.0f, kInk);
  rect(hx, hy + hh - 1.0f, hw, 1.0f, with_alpha(kGoldDeep, 150));
  rect(hx, hy, 4.0f, hh - 2.0f, kGoldDeep);
  rect(hx, hy, 2.0f, hh - 2.0f, kGold);
  const float available = std::max(0.0f, w - 44.0f);
  if (block_text_supports(title)) {
    float scale = 3.0f;
    const float width = block_text_width(title, scale);
    if (width > available && width > 0.0f) scale *= available / width;
    draw_block_text(x + 22.0f, y + 18.0f, scale, title, kGold,
                    rgb(0, 0, 0, 150), 2.0f);
    return;
  }
  const std::string fit = ellipsize(font, title, available);
  draw_label(font, x + 22.0f,
             y + 18.0f + (block_text_height(3.0f) - font.line_height()) * 0.5f,
             fit.c_str(), kGold, rgb(0, 0, 0, 150));
}

// A thin labelled divider: small caption on the left, a rule running right.
inline void draw_section_label(const Font& font, float x, float y, float w,
                               const char* caption) noexcept {
  const float tw = draw_label(font, x, y, caption, kTextDim);
  const float ry = y + font.line_height() * 0.5f;
  rect(x + tw + 10.0f, ry, std::max(0.0f, w - tw - 10.0f), 1.0f, kInk);
  rect(x + tw + 10.0f, ry + 1.0f, std::max(0.0f, w - tw - 10.0f), 1.0f,
       rgb(255, 255, 255, 22));
}

// --- keycaps ---------------------------------------------------------------------------

[[nodiscard]] inline float keycap_width(const Font& font,
                                        const char* key) noexcept {
  return std::max(22.0f, font.measure_text(key) + 12.0f);
}

inline float draw_keycap(const Font& font, float x, float y,
                         const char* key) noexcept {
  const float w = keycap_width(font, key);
  constexpr float h = 22.0f;
  rect(x, y + 2.0f, w, h, rgb(0, 0, 0, 90));
  notched(x, y, w, h, 1.0f, kInk);
  rect(x + 1.0f, y + 1.0f, w - 2.0f, h - 5.0f, kStoneLight);
  rect(x + 1.0f, y + 1.0f, w - 2.0f, 1.0f, rgb(255, 255, 255, 150));
  rect(x + 1.0f, y + h - 4.0f, w - 2.0f, 3.0f, kStoneDark);
  const float tw = font.measure_text(key);
  (void)r2d::draw_text(x + (w - tw) * 0.5f,
                       y + 1.0f + (h - 5.0f - font.line_height()) * 0.5f, key,
                       font, kSlate900);
  return w;
}

// Keycap + caption pair. Returns the total width.
[[nodiscard]] inline float hint_width(const Font& font, const char* key,
                                      const char* label) noexcept {
  return keycap_width(font, key) + 7.0f + font.measure_text(label);
}

inline float draw_hint(const Font& font, float x, float y, const char* key,
                       const char* label,
                       Color label_color = kTextDim) noexcept {
  const float kw = draw_keycap(font, x, y, key);
  draw_label(font, x + kw + 7.0f, y + 1.5f, label, label_color);
  return hint_width(font, key, label);
}

// --- buttons ---------------------------------------------------------------------------

struct ButtonPalette {
  Color fill;
  Color light;
  Color dark;
};

[[nodiscard]] constexpr ButtonPalette button_palette(
    ButtonTone tone, bool hovered, bool disabled) noexcept {
  if (disabled) {
    return {rgb(50, 52, 60), rgb(64, 66, 76), rgb(38, 39, 46)};
  }
  ButtonPalette p{};
  switch (tone) {
    case ButtonTone::primary:
      p = {rgb(72, 136, 62), rgb(134, 208, 106), rgb(38, 86, 38)};
      break;
    case ButtonTone::danger:
      p = {rgb(148, 62, 56), rgb(212, 118, 104), rgb(92, 34, 32)};
      break;
    case ButtonTone::quiet:
      p = {rgb(60, 64, 78), rgb(96, 102, 122), rgb(38, 41, 52)};
      break;
    case ButtonTone::secondary:
    default:
      p = {rgb(86, 90, 106), rgb(128, 134, 154), rgb(50, 53, 65)};
      break;
  }
  if (hovered) {
    p.fill = shade(p.fill, 16);
    p.light = shade(p.light, 14);
  }
  return p;
}

// A labelled, bevelled button. `hovered` adds a cream halo and gold text.
inline void draw_button(const Font& font, float x, float y, float w, float h,
                        const char* label, ButtonTone tone, bool hovered,
                        bool disabled) {
  if (w <= 6.0f || h <= 6.0f) return;
  const bool lit = hovered && !disabled;
  const ButtonPalette p = button_palette(tone, lit, disabled);
  const float lip = disabled ? 2.0f : 4.0f;
  rect(x, y + 3.0f, w, h, rgb(0, 0, 0, 80));
  if (lit) {
    notched(x - 2.0f, y - 2.0f, w + 4.0f, h + 4.0f, 1.0f,
            with_alpha(kCream,
                       150 + static_cast<int>(70.0f * pulse(1.4f))));
  }
  notched(x, y, w, h, 1.0f, kInk);
  vgradient(x + 1.0f, y + 1.0f, w - 2.0f, h - 2.0f - lip, shade(p.fill, 8),
            p.fill, 3.0f);
  rect(x + 1.0f, y + 1.0f, w - 2.0f, 2.0f, p.light);
  rect(x + 1.0f, y + 1.0f, 2.0f, h - 2.0f - lip, p.light);
  rect(x + 1.0f, y + h - 1.0f - lip, w - 2.0f, lip, p.dark);
  if (!disabled) {  // a soft gloss across the upper half of the face
    rect(x + 3.0f, y + 3.0f, w - 6.0f,
         std::max(1.0f, std::floor((h - 2.0f - lip) * 0.36f)),
         rgb(255, 255, 255, lit ? 30 : 16));
    rect(x + 1.0f, y + h - 1.0f - lip, w - 2.0f, 1.0f,
         rgb(0, 0, 0, 60));
  }
  const float ty = y + 1.0f + (h - 2.0f - lip - font.line_height()) * 0.5f;
  const std::string fit = ellipsize(font, label, std::max(0.0f, w - 16.0f));
  const float tw = font.measure_text(fit.c_str());
  const float tx = x + (w - tw) * 0.5f;
  if (disabled) {
    (void)r2d::draw_text(tx, ty, fit.c_str(), font, rgb(116, 120, 134));
  } else {
    draw_label(font, tx, ty, fit.c_str(), lit ? rgb(255, 232, 150) : kText);
  }
}

// --- slots -----------------------------------------------------------------------------

// A recessed inventory cell. `selected` adds the gold frame, `hovered` a
// soft white wash.
inline void draw_slot(float x, float y, float w, float h, bool selected,
                      bool hovered) noexcept {
  if (w <= 6.0f || h <= 6.0f) return;
  if (selected) {
    notched(x - 4.0f, y - 4.0f, w + 8.0f, h + 8.0f, 2.0f,
            with_alpha(kGold, 46));
    notched(x - 3.0f, y - 3.0f, w + 6.0f, h + 6.0f, 1.0f, kInk);
    notched(x - 2.0f, y - 2.0f, w + 4.0f, h + 4.0f, 1.0f,
            mix(kGold, kCream, 0.45f * pulse(1.1f)));
  }
  rect(x, y, w, h, kInk);
  rect(x + 1.0f, y + 1.0f, w - 2.0f, h - 2.0f,
       selected ? kSlate600 : kSlate800);
  rect(x + 1.0f, y + 1.0f, w - 2.0f, 2.0f, rgb(0, 0, 0, 120));
  rect(x + 1.0f, y + 1.0f, 2.0f, h - 2.0f, rgb(0, 0, 0, 90));
  rect(x + 1.0f, y + h - 2.0f, w - 2.0f, 1.0f, rgb(255, 255, 255, 30));
  rect(x + w - 2.0f, y + 1.0f, 1.0f, h - 2.0f, rgb(255, 255, 255, 22));
  if (hovered) {
    rect(x + 2.0f, y + 2.0f, w - 4.0f, h - 4.0f, rgb(255, 255, 255, 34));
    const Color edge = with_alpha(kCream, 150);
    rect(x + 1.0f, y + 1.0f, w - 2.0f, 1.0f, edge);
    rect(x + 1.0f, y + h - 2.0f, w - 2.0f, 1.0f, edge);
    rect(x + 1.0f, y + 1.0f, 1.0f, h - 2.0f, edge);
    rect(x + w - 2.0f, y + 1.0f, 1.0f, h - 2.0f, edge);
  }
}

// The in-world hotbar's translucent well. The selected slot gets a cream
// frame with a gold glow so it stays readable over any terrain.
inline void draw_hotbar_slot(float x, float y, float size,
                             bool selected) noexcept {
  if (selected) {
    notched(x - 5.0f, y - 5.0f, size + 10.0f, size + 10.0f, 2.0f,
            with_alpha(kGold, 44));
    notched(x - 3.0f, y - 3.0f, size + 6.0f, size + 6.0f, 1.0f, kInk);
    notched(x - 2.0f, y - 2.0f, size + 4.0f, size + 4.0f, 1.0f,
            mix(kCream, kGold, 0.55f * pulse(0.9f)));
  }
  rect(x, y, size, size, rgb(9, 10, 14, 236));
  rect(x + 1.0f, y + 1.0f, size - 2.0f, size - 2.0f,
       selected ? rgb(70, 76, 96, 230) : rgb(32, 35, 45, 214));
  rect(x + 1.0f, y + 1.0f, size - 2.0f, 2.0f, rgb(0, 0, 0, 110));
  rect(x + 1.0f, y + 1.0f, 2.0f, size - 2.0f, rgb(0, 0, 0, 80));
  rect(x + 1.0f, y + size - 2.0f, size - 2.0f, 1.0f, rgb(255, 255, 255, 30));
  rect(x + size - 2.0f, y + 1.0f, 1.0f, size - 2.0f, rgb(255, 255, 255, 22));
}

// Stack count on a slot: bottom-right, cream with a one-pixel ink outline so
// it stays legible over bright block art.
inline void draw_stack_count(const Font& font, float slot_x, float slot_y,
                             float size, unsigned count) noexcept {
  char amount[12]{};
  std::snprintf(amount, sizeof(amount), "%u", count);
  const float w = font.measure_text(amount);
  const float tx = slot_x + size - 3.0f - w;
  const float ty = slot_y + size - font.line_height() + 1.0f;
  const Color outline = rgb(0, 0, 0, 210);
  (void)r2d::draw_text(tx + 1.0f, ty, amount, font, outline);
  (void)r2d::draw_text(tx - 1.0f, ty, amount, font, outline);
  (void)r2d::draw_text(tx, ty + 1.0f, amount, font, outline);
  (void)r2d::draw_text(tx, ty - 1.0f, amount, font, outline);
  draw_label(font, tx, ty, amount, kCream);
}

// --- isometric block icons ---------------------------------------------------------
// A block drawn as the classic three-face cube: lit top, mid-shade left,
// dark right. The geometry is plain data so a test can pin it.

struct IsoCube {
  float top[4][2];
  float left[4][2];
  float right[4][2];
};

namespace detail {
inline void set_quad(float (&q)[4][2], float ax, float ay, float bx, float by,
                     float cx, float cy, float dx, float dy) noexcept {
  q[0][0] = ax; q[0][1] = ay;
  q[1][0] = bx; q[1][1] = by;
  q[2][0] = cx; q[2][1] = cy;
  q[3][0] = dx; q[3][1] = dy;
}
}  // namespace detail

// The cube inside the square [x, x + size] x [y, y + size]. Corner order:
// top = (apex, right, centre, left); left = (upper-left, centre, bottom,
// lower-left); right = (centre, upper-right, lower-right, bottom).
[[nodiscard]] inline IsoCube iso_cube_geometry(float x, float y,
                                               float size) noexcept {
  const float cx = x + size * 0.5f;
  const float xl = x + size * 0.06f;
  const float xr = x + size * 0.94f;
  const float yt = y + size * 0.03f;
  const float yu = y + size * 0.265f;
  const float yc = y + size * 0.50f;
  const float yl = y + size * 0.735f;
  const float yb = y + size * 0.97f;
  IsoCube cube{};
  detail::set_quad(cube.top, cx, yt, xr, yu, cx, yc, xl, yu);
  detail::set_quad(cube.left, xl, yu, cx, yc, cx, yb, xl, yl);
  detail::set_quad(cube.right, cx, yc, xr, yu, xr, yl, cx, yb);
  return cube;
}

inline void draw_iso_cube(float x, float y, float size, r2d::Texture top,
                          r2d::Texture left, r2d::Texture right) noexcept {
  if (size < 8.0f) return;
  const IsoCube g = iso_cube_geometry(x, y, size);
  static constexpr float kUv[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
  const auto shaded = [](float k, float (&out)[4][4]) {
    for (auto& corner : out) {
      corner[0] = k;
      corner[1] = k;
      corner[2] = k;
      corner[3] = 1.0f;
    }
  };
  float top_c[4][4];
  float left_c[4][4];
  float right_c[4][4];
  shaded(1.0f, top_c);
  shaded(0.78f, left_c);
  shaded(0.56f, right_c);
  r2d::draw_vertex_quad(g.top, kUv, top_c, top);
  r2d::draw_vertex_quad(g.left, kUv, left_c, left);
  r2d::draw_vertex_quad(g.right, kUv, right_c, right);

  // Ink silhouette + the two inner creases keep the faces distinct.
  const float t = std::max(1.0f, std::floor(size / 22.0f));
  const Color ink = rgb(0, 0, 0, 170);
  const auto edge = [&](const float (&a)[2], const float (&b)[2], Color c) {
    r2d::draw_line(a[0], a[1], b[0], b[1], t, c);
  };
  edge(g.top[0], g.top[1], ink);
  edge(g.right[1], g.right[2], ink);
  edge(g.right[2], g.right[3], ink);
  edge(g.left[2], g.left[3], ink);
  edge(g.left[3], g.left[0], ink);
  edge(g.left[0], g.top[0], ink);
  edge(g.top[3], g.top[2], rgb(0, 0, 0, 70));
  edge(g.top[2], g.top[1], rgb(0, 0, 0, 90));
  edge(g.left[1], g.left[2], rgb(0, 0, 0, 90));
  edge(g.top[3], g.top[0], rgb(255, 255, 255, 70));
}

// --- bars --------------------------------------------------------------------------------

[[nodiscard]] inline Color durability_color(
    float fraction, ColorPalette choice = active_palette) noexcept {
  if (choice == ColorPalette::colorblind_safe) {
    return fraction > 0.5f ? kMoss : fraction > 0.25f ? kGold : kRed;
  }
  return fraction > 0.5f    ? rgb(98, 198, 78)
         : fraction > 0.25f ? rgb(232, 192, 58)
                            : rgb(210, 66, 56);
}

// A thin inset progress bar (durability, mining).
inline void draw_progress(float x, float y, float w, float h, float fraction,
                          Color fill) noexcept {
  const float t = fraction < 0.0f ? 0.0f : (fraction > 1.0f ? 1.0f : fraction);
  rect(x, y, w, h, rgb(0, 0, 0, 235));
  const float fw = std::floor((w - 2.0f) * t);
  rect(x + 1.0f, y + 1.0f, w - 2.0f, h - 2.0f, rgb(36, 38, 46, 240));
  if (fw > 0.0f) {
    rect(x + 1.0f, y + 1.0f, fw, h - 2.0f, fill);
    rect(x + 1.0f, y + 1.0f, fw, 1.0f, shade(fill, 60));
    if (h >= 6.0f) rect(x + 1.0f, y + h - 2.0f, fw, 1.0f, shade(fill, -46));
  }
}

// A horizontal slider: recessed track, moss fill, quarter ticks, stone knob.
inline void draw_slider(float x, float y, float w, float h, float t,
                        bool hovered) noexcept {
  const float k = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
  rect(x - 1.0f, y - 1.0f, w + 2.0f, h + 2.0f, kInk);
  rect(x, y, w, h, kSlate900);
  rect(x, y, w, 2.0f, rgb(0, 0, 0, 100));
  const float fill_w = std::floor(w * k);
  if (fill_w > 0.0f) {
    vgradient(x, y, fill_w, h, kMoss, kMossDark, 2.0f);
    rect(x, y, fill_w, 1.0f, rgb(255, 255, 255, 80));
  }
  for (int i = 1; i < 4; ++i) {
    rect(std::floor(x + w * static_cast<float>(i) * 0.25f), y, 1.0f, h,
         rgb(255, 255, 255, 26));
  }
  const float kx = std::floor(x + w * k);
  const float kw = 12.0f;
  const float kh = h + 12.0f;
  const float kl = kx - kw * 0.5f;
  const float ky = y - 6.0f;
  rect(kl + 2.0f, ky + 4.0f, kw, kh, rgb(0, 0, 0, 80));
  rect(kl - 1.0f, ky - 1.0f, kw + 2.0f, kh + 2.0f, kInk);
  vgradient(kl, ky, kw, kh, hovered ? kCream : rgb(206, 210, 220),
            hovered ? rgb(214, 190, 120) : rgb(130, 134, 148), 3.0f);
  rect(kl, ky, 2.0f, kh, rgb(255, 255, 255, 120));
  rect(kl + kw - 2.0f, ky, 2.0f, kh, rgb(0, 0, 0, 70));
  rect(kx - 1.0f, ky + 5.0f, 2.0f, kh - 10.0f, rgb(0, 0, 0, 90));
}

// --- overlays ---------------------------------------------------------------------------

// The modal shade drawn over the world + HUD beneath a menu: a flat tint plus
// a darker top and bottom for a soft vignette.
inline void draw_scrim(float frame_w, float frame_h) noexcept {
  rect(0.0f, 0.0f, frame_w, frame_h, rgb(6, 8, 14, 124));
  const float band = std::min(frame_h * 0.30f, 220.0f);
  vgradient(0.0f, 0.0f, frame_w, band, rgb(0, 0, 0, 92), rgb(0, 0, 0, 0),
            8.0f);
  vgradient(0.0f, frame_h - band, frame_w, band, rgb(0, 0, 0, 0),
            rgb(0, 0, 0, 108), 8.0f);
}

// A floating tooltip beside the pointer, kept fully on screen. `second` may
// be null.
inline void draw_tooltip(const Font& font, float mouse_x, float mouse_y,
                         float frame_w, float frame_h, const char* first,
                         const char* second, Color first_color = kCream,
                         Color second_color = kTextDim) noexcept {
  const float lh = font.line_height();
  const float w1 = font.measure_text(first);
  const float w2 = second != nullptr ? font.measure_text(second) : 0.0f;
  const float w = std::max(w1, w2) + 22.0f;
  const float h = (second != nullptr ? lh * 2.0f : lh) + 14.0f;
  float x = mouse_x + 16.0f;
  float y = mouse_y - 4.0f;
  if (x + w > frame_w - 6.0f) x = mouse_x - w - 12.0f;
  x = std::max(6.0f, x);
  y = std::min(y, frame_h - h - 6.0f);
  y = std::max(6.0f, y);
  rect(x + 3.0f, y + 4.0f, w, h, rgb(0, 0, 0, 80));
  notched(x, y, w, h, 2.0f, kInk);
  notched(x + 1.0f, y + 1.0f, w - 2.0f, h - 2.0f, 1.0f, kStoneMid);
  vgradient(x + 2.0f, y + 2.0f, w - 4.0f, h - 4.0f, rgb(30, 26, 46, 248),
            rgb(16, 17, 26, 248), 3.0f);
  rect(x + 3.0f, y + 2.0f, w - 6.0f, 1.0f, with_alpha(first_color, 120));
  draw_label(font, x + 11.0f, y + 7.0f, first, first_color);
  if (second != nullptr) {
    draw_label(font, x + 11.0f, y + 7.0f + lh, second, second_color);
  }
}

}  // namespace voxel::ui_theme
