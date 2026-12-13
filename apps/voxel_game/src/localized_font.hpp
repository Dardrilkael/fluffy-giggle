// English/PT-BR glyph preparation over the renderer's existing face stack.
#pragma once

#include <ws/ui/renderer2d.hpp>

namespace voxel {

// The HUD's baked font with one platform face for non-ASCII resources.
[[nodiscard]] ws::ui::r2d::Font load_hud_font();

// Adds the first available platform face to an already-baked font. Exposed
// separately so headless tests can exercise the real face stack.
[[nodiscard]] bool add_localized_font_face(ws::ui::r2d::Font& font);

// Requests and bakes every English/PT-BR resource glyph. Safe to call again
// after a runtime language switch; already-baked glyphs are not requested.
void prepare_localized_font(ws::ui::r2d::Font& font);

}  // namespace voxel
