#pragma once

// Test-only: the recording state behind the stub r2d seam in
// ui_gui_r2d_stub.cpp. The acceptance test asserts the gui really drew
// through the free-function seam - without that, "links without a
// renderer" could pass with the gui silently drawing nothing, so every
// stubbed call counts itself here and a few keep the values the tests
// reason about.

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace ws::ui::r2d {
class Font;  // the last-text font records a pointer identity, nothing more
}

namespace ws::ui::gui_test {

struct StubDraw {
    float x = 0.0f;
    float y = 0.0f;
    float width = 0.0f;
    float height = 0.0f;
    float radius = 0.0f;
    std::uint32_t color = 0;
};

struct StubDraws {
    std::uint32_t quads = 0;          // draw_quad calls
    std::uint32_t rounded = 0;        // draw_rounded_quad calls
    std::uint32_t sprites = 0;        // draw_sprite calls
    std::uint32_t texts = 0;          // draw_text calls
    std::uint32_t clip_pushes = 0;    // push_clip + push_clip_escape
    std::uint32_t clip_pops = 0;      // pop_clip
    std::uint32_t layer_sets = 0;    // set_layer
    std::uint32_t last_layer = 0;     // the most recent set_layer value
    std::uint32_t max_layer = 0;      // the highest set_layer value
    std::uint32_t tint_pushes = 0;   // push_tint (the P4 overlay fades)
    std::uint32_t tint_pops = 0;     // pop_tint
    std::uint32_t last_tint = 0xFFFFFFFFu;  // the most recent push_tint color
    float last_text_advance = -1.0f;  // the most recent draw_text return
    // The most recent draw_text STRING (a copy, not a pointer - the
    // caller's buffer may be gone by assert time). The string-table
    // tests read it to pin WHAT the gui drew, not just how much.
    std::string last_text;
    // Every draw_text this run, in draw order - the label-rows tests
    // (the panels' persistent labels) walk it to find one row among
    // many where last_text only answers the final draw. reset()
    // clears it with everything else.
    std::vector<std::string> text_log;
    // The typography pass's own pair: the most recent draw_text COLOR
    // and FONT (pointer identity - the muted rung's placeholder/tab
    // assertions and the heading's strong-face assertion compare
    // against the theme's tokens and the caller's face, never the
    // glyphs). The font is opaque here on purpose: the stub never
    // dereferences it.
    std::uint32_t last_text_color = 0u;
    const ws::ui::r2d::Font* last_text_font = nullptr;
    // The P5 primitives, counted at their own seams: an outline records
    // itself here AND its two quads in `rounded` (the real renderer emits
    // exactly that pair of draw_rounded_quad calls; the shadow's four
    // layers land in `rounded` too), so one counter stays the whole truth.
    std::uint32_t outlines = 0;       // draw_rounded_outline calls
    std::uint32_t shadows = 0;        // draw_shadow calls
    // The line primitive, at its own seam: the tab strip's close x is
    // two crossing strokes, so the counter is the whole mark (a
    // closable strip of N tabs answers exactly 2N). The most recent
    // stroke's thickness and color pin the mark's ink (muted at rest,
    // full text under the pointer).
    std::uint32_t lines = 0;          // draw_line calls (the 2D form)
    float last_line_thickness = -1.0f;  // the most recent draw_line stroke
    std::uint32_t last_line_color = 0u;
    // The most recent rounded-quad color (the P6 variant tests resolve
    // button faces through it - the stub keeps the last, the tests pin
    // the draw order they know).
    std::uint32_t last_rounded_color = 0;
    std::uint32_t last_quad_color = 0;
    float last_text_x = 0.0f;
    float last_text_y = 0.0f;
    float last_sprite_x = 0.0f;
    float last_sprite_y = 0.0f;
    float last_sprite_size = 0.0f;
    // Geometry-recording additions for the visual widget suites. Existing
    // count-based tests keep their counters; these vectors retain draw order.
    std::vector<StubDraw> quad_log;
    std::vector<StubDraw> rounded_log;
    // The most recent rounded-quad radius (the P5 pill tests resolve the
    // toggle track / scrollbar thumb radii through it).
    float last_rounded_radius = -1.0f;
    // The FIRST rounded-quad radius since the last reset - the toggle
    // draw's track (its knob paints after it), the scrollbar's thumb.
    float first_rounded_radius = -1.0f;

    // The vertex-quad form (Renderer2DCanvas strokes and its cached
    // series replay): with `record_vertex_quads` set, every
    // draw_vertex_quad appends its four corners (x0 y0 x1 y1 x2 y2 x3 y3)
    // in draw order, so a test can pin WHERE the geometry landed. Off by
    // default (a large plot is tens of thousands of quads), and reset()
    // clears it with everything else - set it after the reset.
    bool record_vertex_quads = false;
    std::vector<std::array<float, 8>> vertex_quads;

    // The per-frame reset, mirroring what the real renderer does to its
    // command buffer: the recorded logs are cleared IN PLACE, so their
    // CAPACITY survives. `*this = StubDraws{}` would free every vector
    // and make the next frame pay for it again - under the debug CRT's
    // iterator checks that is one 16-byte proxy per container per frame,
    // and a recording seam that charges the frame it only observes is
    // measuring itself, not the gui. Value members keep exactly the
    // defaults `*this = StubDraws{}` gave them (verified against the
    // initializers above), so every existing assertion reads unchanged.
    void reset() {
        quads = 0;
        rounded = 0;
        sprites = 0;
        texts = 0;
        clip_pushes = 0;
        clip_pops = 0;
        layer_sets = 0;
        last_layer = 0;
        max_layer = 0;
        tint_pushes = 0;
        tint_pops = 0;
        last_tint = 0xFFFFFFFFu;
        last_text_advance = -1.0f;
        last_text.clear();
        text_log.clear();
        last_text_color = 0u;
        last_text_font = nullptr;
        outlines = 0;
        shadows = 0;
        lines = 0;
        last_line_thickness = -1.0f;
        last_line_color = 0u;
        last_rounded_color = 0u;
        last_quad_color = 0u;
        last_text_x = 0.0f;
        last_text_y = 0.0f;
        last_sprite_x = 0.0f;
        last_sprite_y = 0.0f;
        last_sprite_size = 0.0f;
        quad_log.clear();
        rounded_log.clear();
        last_rounded_radius = -1.0f;
        first_rounded_radius = -1.0f;
        record_vertex_quads = false;
        vertex_quads.clear();
    }
};

extern StubDraws stub;

}  // namespace ws::ui::gui_test
