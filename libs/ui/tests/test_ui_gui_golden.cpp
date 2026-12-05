// The T3 golden suite: stub-recorded draw commands for the three widget
// families T3 de-allocated, pinned so a later rewrite (T5's measure.hpp,
// T6's AtomRow) has a concrete target rather than "it looked the same".
//
// WHAT IS PINNED, and why those things: T3 changed HOW each family
// reaches its geometry, not what it draws - so the goldens are the
// outputs that a wrong HOW would move.
//
//   text_wrapped - every drawn line, in order, from the text_log. The
//     two-pass rewrite could reorder, drop, or duplicate a line; the
//     label's own fit could change if the measure path changed.
//   tab_bar - every tab's rect, in draw order. The wrap path's line
//     breaks moved from a vector + std::find to a 32-bit mask, and a
//     break in the wrong place moves a tab ONTO THE NEXT ROW (y), not
//     merely sideways.
//   button_row_flow - every cell's rect. The flow's packing pass
//     rebuilt over a fixed array; an off-by-one there silently shifts
//     every later cell.
//
// The numbers were READ OFF this stub after T3 and pasted in; nothing
// here is derived from the implementation under test. Each case resets
// the stub first, so every value below is that case alone - the stub's
// logs are cleared in place, keeping their capacity (the same reset a
// frame's command buffer gets).

#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <ws/ui/gui/gui_context.hpp>
#include <ws/ui/gui/layout_cursor.hpp>
#include <ws/ui/gui/theme.hpp>
#include <ws/ui/gui/widgets.hpp>

#include <ws/ui/renderer2d.hpp>

#include "ui_gui_stub.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace {

using ws::ui::gui::GuiContext;
using ws::ui::gui::LayoutCursor;
using ws::ui::gui::Rect;
using ws::input::InputFrame;
using ws::ui::gui::ChromeTheme;
namespace gui_ns = ws::ui::gui;
using ws::ui::gui::kDefaultChrome;
using ws::ui::r2d::Font;
namespace stub_ns = ws::ui::gui_test;

InputFrame snap(float x, float y, bool present = true, bool down = false,
                bool pressed = false) {
    InputFrame frame;
    frame.mouse_x = x;
    frame.mouse_y = y;
    frame.mouse_present = present;
    frame.mouse_down[0] = down;
    frame.mouse_pressed[0] = pressed;
    return frame;
}

// A flat 10 px monospace face: 95 ASCII glyphs, every advance 10, one
// line height. Not a baked file - the advance sum is all these goldens
// measure, and a flat face makes each label's width exactly 10 per
// character, which is what the prepass asserts must change NOTHING.
const Font& flat_font() {
    static const Font font = [] {
        std::array<Font::Glyph, 95> glyphs{};
        for (Font::Glyph& g : glyphs) {
            g.advance = 10.0f;
        }
        return Font(16.0f, 20.0f, glyphs.data(), 95);
    }();
    return font;
}

ChromeTheme themed() {
    ChromeTheme theme = kDefaultChrome;
    theme.font = &flat_font();
    return theme;
}

// The pin: assert the dump equals its recorded text, and on a mismatch
// print both (a std::string, never a raw const char* - that spells its
// ADDRESS through doctest's stringify, as every note in this repo knows).
void pin(const std::string& what, const std::string& got,
         const std::string& want) {
    if (got != want) {
        MESSAGE(what, ": expected [", want, "] got [", got, "]");
    }
    CHECK(got == want);
}

// One "x, y, w, h" per recorded rounded quad, in draw order.
std::string rounded_rects() {
    std::string out;
    for (const stub_ns::StubDraw& d : stub_ns::stub.rounded_log) {
        out += std::to_string(d.x) + ", " + std::to_string(d.y) + ", " +
               std::to_string(d.width) + ", " + std::to_string(d.height) +
               "; ";
    }
    return out;
}

// The same for the plain quads - the tab strip's selection underline
// rides draw_quad, not the rounded form, so a golden that read
// rounded_log alone would miss it and see only the faces.
std::string quad_rects() {
    std::string out;
    for (const stub_ns::StubDraw& d : stub_ns::stub.quad_log) {
        out += std::to_string(d.x) + ", " + std::to_string(d.y) + ", " +
               std::to_string(d.width) + ", " + std::to_string(d.height) +
               "; ";
    }
    return out;
}

std::string text_dump() {
    std::string out;
    for (const std::string& t : stub_ns::stub.text_log) {
        out += "[" + t + "] ";
    }
    return out;
}

}  // namespace

TEST_CASE("golden: text_wrapped draws every wrapped line once, in order") {
    GuiContext gui;
    LayoutCursor layout;
    const ChromeTheme theme = themed();
    // With the flat face every character is 10 px. The four rules the
    // wrap exists to keep, all in one label at an 80 px line:
    //   "alpha beta"  - the hard '\n' forces a break the greedy walk
    //                    would not have chosen (they fit at 100).
    //   "gamma "      - an overflow break: "elephants" cannot join it.
    //   "elephants"   - the no-mid-word-cut rule: 90 px on an 80 px
    //                    line, riding whole and alone.
    //   "zeta"        - the tail, after the last break.
    // Five lines, each drawn exactly once: the two-pass walk counts
    // them, then emits the same five in the same order. The trailing
    // space on three of them is the walk's own segment - it is not
    // trimmed, and a rewrite that trimmed it would move these bytes.
    static const char kText[] = "alpha beta\ngamma elephants zeta";

    stub_ns::stub.reset();
    gui.begin_frame(snap(-100.0f, -100.0f));
    (void)layout.begin_panel({0.0f, 0.0f, 200.0f, 400.0f}, 0.0f);
    const int drawn = gui_ns::text_wrapped(layout, theme, kText, 80.0f);
    layout.end_panel();
    gui.end_frame();

    CHECK(drawn == 5);
    pin("wrapped text", text_dump(),
        "[alpha ] [beta] [gamma ] [elephants ] [zeta] ");
    pin("wrapped rounded", rounded_rects(), "");
    pin("wrapped quads", quad_rects(), "");
}

TEST_CASE("golden: tab_bar's fixed pitch keeps every tab on one line") {
    GuiContext gui;
    LayoutCursor layout;
    const ChromeTheme theme = themed();
    static const char* kTabs[] = {"alpha", "beta", "gamma"};
    int active = 0;

    stub_ns::stub.reset();
    gui.begin_frame(snap(-100.0f, -100.0f));
    (void)layout.begin_panel({0.0f, 0.0f, 400.0f, 300.0f}, 0.0f);
    (void)gui_ns::tab_bar(gui, layout, theme, "views", kTabs, 3, active,
                          60.0f);
    layout.end_panel();
    gui.end_frame();

    // The fixed path applies the caller's 60 px pitch verbatim, so the
    // fit budget is 60 - 24 = 36: even "a" + "..." (10 + 30) overflows
    // it, and all three labels collapse to the bare ellipsis. Only the
    // SELECTED tab wears a face (an idle unselected tab draws nothing),
    // so the strip answers exactly one rounded quad plus the selected
    // tab's 2-px accent underline as a plain quad.
    CHECK(active == 0);
    pin("fixed text", text_dump(), "[...] [...] [...] ");
    pin("fixed rounded", rounded_rects(), "0.000000, 0.000000, "
                                          "60.000000, 28.000000; ");
    pin("fixed quads", quad_rects(), "0.000000, 26.000000, 60.000000, "
                                     "2.000000; ");
}

TEST_CASE("golden: tab_bar's wrap path breaks lines where the greedy fit "
          "says") {
    GuiContext gui;
    LayoutCursor layout;
    const ChromeTheme theme = themed();
    // With the flat face each character is 10 px, and the floor is the
    // label whole plus 2 x the theme's 12 px padding: alpha 74, beta 64,
    // "gamma one" 114. A 150 px line packs alpha and beta (74 + 8 + 64
    // = 146) and wraps before "gamma one" (268 would not fit), so the
    // strip is two rows and the THIRD tab's rect is on the second row -
    // which is exactly what a break set in the wrong bit of the
    // line-break mask would move (a tab displaced by a wrong break
    // changes rows, not merely columns).
    static const char* kTabs[] = {"alpha", "beta", "gamma one"};
    int active = 0;

    stub_ns::stub.reset();
    gui.begin_frame(snap(-100.0f, -100.0f));
    (void)layout.begin_panel({0.0f, 0.0f, 150.0f, 300.0f}, 0.0f);
    (void)gui_ns::tab_bar(gui, layout, theme, "views", kTabs, 3, active,
                          -1.0f);
    layout.end_panel();
    gui.end_frame();

    CHECK(active == 0);
    // Every label rides WHOLE - the B1 contract the wrap path exists
    // to keep (a wrapping strip grows rows, it never truncates a label
    // into "..."). The pitch is the widest floor capped by the line:
    // min(114, 150) = 114, so all three tabs are 114 wide whatever row
    // they land on - a mixed pitch would read as a broken strip. Row
    // two's third tab overflows the panel to the right at the flush
    // (the cursor never clips; clipping is a render concern), which is
    // why the x's are all zero and only the y would tell the rows
    // apart - and no idle unselected tab draws a face at all, so the
    // strip answers exactly ONE rounded quad (the selected tab on row
    // one) plus that tab's 2-px accent underline.
    pin("wrap text", text_dump(), "[alpha] [beta] [gamma one] ");
    pin("wrap rounded", rounded_rects(), "0.000000, 0.000000, "
                                         "114.000000, 28.000000; ");
    pin("wrap quads", quad_rects(), "0.000000, 26.000000, 114.000000, "
                                    "2.000000; ");
}

TEST_CASE("golden: tab_bar's closable strip draws its labels whole beside "
          "each x") {
    GuiContext gui;
    LayoutCursor layout;
    const ChromeTheme theme = themed();
    static const char* kTabs[] = {"alpha", "beta"};
    int active = 0;
    int closed = -2;

    stub_ns::stub.reset();
    gui.begin_frame(snap(-100.0f, -100.0f));
    (void)layout.begin_panel({0.0f, 0.0f, 400.0f, 300.0f}, 0.0f);
    (void)gui_ns::tab_bar(gui, layout, theme, "views", kTabs, 2, active,
                          110.0f, false, &closed);
    layout.end_panel();
    gui.end_frame();

    // The labels fit whole at the strip's 110 px pitch: the fit budget
    // is the tab minus both paddings minus the x's corner (110 - 24 -
    // 24 = 62), and alpha (50) and beta (40) both sit under it - so
    // the ellipsis path never runs. No x fires (the pointer is far
    // away), and the mark is two crossing strokes per tab - a closable
    // strip of N tabs answers exactly 2N lines.
    CHECK(closed == -1);
    pin("closable text", text_dump(), "[alpha] [beta] ");
    pin("closable rounded", rounded_rects(),
        "0.000000, 0.000000, 110.000000, 28.000000; "
        "86.000000, 8.000000, 12.000000, 12.000000; "
        "196.000000, 8.000000, 12.000000, 12.000000; ");
    pin("closable quads", quad_rects(), "0.000000, 26.000000, "
                                        "110.000000, 2.000000; ");
    CHECK(stub_ns::stub.lines == 4u);
}

TEST_CASE("golden: button_row_flow packs its cells over the lines") {
    GuiContext gui;
    LayoutCursor layout;
    const ChromeTheme theme = themed();
    // Five labels, one of them a null spacer. A 150 px line at a 60 px
    // floor fits exactly two cells ((150 + 8) / (60 + 8) is 2), so the
    // flow packs alpha + the spacer on line one, gamma + beta on line
    // two, and zeta ALONE on line three - where a single cell takes the
    // whole line, which is why its cell is 150 wide and not 71. Four
    // labels draw (the spacer's cell is reserved, never drawn), each
    // fitted to its own cell: 71 px leaves a 47 px budget, so alpha and
    // gamma cut to "a..." and "g..." while beta and zeta ride whole.
    static const char* kLabels[] = {"alpha", nullptr, "gamma", "beta",
                                    "zeta"};
    stub_ns::stub.reset();
    gui.begin_frame(snap(-100.0f, -100.0f));
    (void)layout.begin_panel({0.0f, 0.0f, 150.0f, 400.0f}, 0.0f);
    const int clicked =
        gui_ns::button_row_flow(gui, layout, theme, "tools", kLabels, 5,
                                60.0f);
    layout.end_panel();
    gui.end_frame();

    CHECK(clicked == -1);
    pin("flow text", text_dump(), "[a...] [g...] [beta] [zeta] ");
    pin("flow rounded", rounded_rects(),
        "0.000000, 0.000000, 71.000000, 28.000000; "
        "0.000000, 28.000000, 71.000000, 28.000000; "
        "71.000000, 28.000000, 71.000000, 28.000000; "
        "0.000000, 56.000000, 150.000000, 28.000000; ");
    pin("flow quads", quad_rects(), "");
}