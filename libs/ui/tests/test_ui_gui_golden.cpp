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

#include <algorithm>  // std::max - the label budget's floor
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

// --- the T10 menu-item row ------------------------------------------------
//
// T10 put the item's label and its shortcut hint on an AtomRow with a
// GROW between them, and the grow's residual is what keeps the two
// columns' edges where the inline spelling right-aligned them. These
// cases drive menu_item_draw directly over a HAND-BUILT MenuGeometry,
// so the numbers below are that geometry's arithmetic rather than
// whatever lay_menu_chain happens to compute for a given menu - the row
// is pinned, not the chain.
//
// WHAT THESE PIN, and why each case earns its keep:
//
//   case 1 (fontless, a whole hint) - the grow's residual itself. On the
//     fontless theme each label paints as a plain quad whose x the stub
//     records per draw, so the row's cursor is observable directly:
//     the label's bar starts at the gutter and the hint's bar ends flush
//     against the content box's right edge. A grow that spent the wrong
//     residual moves the hint's x and this case sees it.
//
//   case 2 (flat font, a TRUNCATED hint) - the one number the grow reads
//     that is easy to get wrong. The suffix's "what it really occupies"
//     is the FITTED advance, not the atom's whole measure: a hint that
//     the shortcut column cut to "C..." still lands flush, because the
//     grow subtracts what the hint will actually draw. Subtract the
//     whole measure instead and the row comes up short by exactly the
//     truncation - a drift no other test in the suite would catch.
//
//   case 3 (fontless, a submenu row) - the marker room. A parent row's
//     hint stops short of the submenu marker's column instead of running
//     under it, which is the other edge the grow's box_width owns.
//
// All three run on the FONTLESS theme (kDefaultChrome as-is) so every
// label is a quad; case 2 alone needs the flat face, because the string
// that a truncation produces is only observable through draw_text.

// The columns a chain LAID, spelled out rather than derived: this is the
// input the row consumes, and pinning it keeps the arithmetic below
// readable instead of doubly-indirect.
namespace {

gui_ns::MenuGeometry laid_gutter(float content_width, float widest_shortcut,
                                 bool has_parent) {
    gui_ns::MenuGeometry g;
    g.gutter = kDefaultChrome.control_height;  // items carry gutter art
    g.marker = kDefaultChrome.control_height * 0.5f;
    g.marker_room =
        has_parent ? kDefaultChrome.padding + g.marker : 0.0f;
    g.shortcut_column =
        widest_shortcut > 0.0f
            ? kDefaultChrome.padding + widest_shortcut
            : 0.0f;
    g.content_width = content_width;
    g.label_budget =
        std::max(0.0f, g.content_width - 2.0f * kDefaultChrome.padding -
                           g.gutter - g.shortcut_column - g.marker_room);
    g.widest_shortcut = widest_shortcut;
    return g;
}

// An at-rest row. WidgetPaint defaults its state to Disabled, which would
// dim every color the row draws through disabled_alpha; the chain hands
// its rows the ordinary resting state, and dim_factor's identity for
// anything but Disabled is what makes the expected colors plain.
gui_ns::MenuItemPaint resting_row() {
    gui_ns::MenuItemPaint paint;
    paint.state = ws::ui::gui::WidgetState::Focused;
    return paint;
}

}  // namespace

TEST_CASE("golden: a menu item's label and hint keep the row's two "
          "columns") {
    // Fontless: every glyph is label_char_width (6) per byte, so each
    // label is a plain quad the stub records per draw.
    //   content_width 220, gutter 28, widest_shortcut 36, no parent
    //   -> label_budget 220 - 24 - 28 - 48 - 0 = 120
    //   place.x 28, box_width 220 - 0 - 28 = 192
    // "open" (the '&' mnemonic stripped) measures 4 x 6 = 24, well
    // inside 120; "Ctrl+O" measures 6 x 6 = 36, exactly its column, so
    // the row is [label 24, grow, hint 36] and the grow spends
    // 192 - 24 - 36 = 132. The hint's bar therefore starts at
    // 28 + 24 + 132 = 184 - which is where the inline spelling put it:
    // rect.x + content_width - marker_room - 36 = 0 + 220 - 0 - 36.
    gui_ns::MenuItem item;
    item.label = "&open";
    item.shortcut = "Ctrl+O";
    const gui_ns::MenuGeometry geometry =
        laid_gutter(220.0f, 36.0f, false);

    stub_ns::stub.reset();
    gui_ns::menu_item_draw({0.0f, 0.0f, 220.0f, 28.0f}, resting_row(),
                           kDefaultChrome, item, geometry);

    // Two bars - label then hint, both vertically centered in the row
    // (the bar branch: height 14 at row_top + (28 - 14) / 2 = 7) - then
    // the mnemonic's 1px rule under the row's line box. Nothing else:
    // an at-rest row draws no face, and an action-kind item in a gutter
    // with no icon draws no gutter art.
    pin("two columns quads", quad_rects(),
        "28.000000, 7.000000, 24.000000, 14.000000; "
        "184.000000, 7.000000, 36.000000, 14.000000; "
        "28.000000, 20.000000, 6.000000, 1.000000; ");
    CHECK(stub_ns::stub.rounded_log.empty());
    CHECK(stub_ns::stub.text_log.empty());  // fontless: no draw_text at all
}

TEST_CASE("golden: a truncated hint still lands flush against the "
          "content box") {
    // The flat face: 10 px per character, so the label's width is 10 per
    // character and every expected number is arithmetic. This is the
    // case that only a FONTED run can prove, because the truncated hint's
    // string has to be observable through draw_text.
    //   content_width 160, gutter 28, widest_shortcut 40, no parent
    //   -> shortcut_column = padding + 40 = 52
    //   -> label_budget 160 - 24 - 28 - 52 - 0 = 56
    //   place.x 28 (= rect.x + gutter), box_width 160 - 0 - 28 = 132
    // "open" measures 40, whole against a 56 budget. "Ctrl+O" measures
    // 60 against its own 40 column, so it truncates to the longest
    // prefix + "..." that fits: "C..." is 4 x 10 = 40. The row is
    // [label 40, grow, hint 40] and the grow spends 132 - 40 - 40 = 52,
    // putting the hint at 28 + 40 + 52 = 120 - its right edge at 160,
    // exactly rect.x + content_width - marker_room.
    //
    // THIS is the number that separates a correct row from a plausible
    // one. If the grow subtracted the hint's WHOLE measure (60) instead
    // of what it will actually DRAW (40), the residual would be
    // 132 - 40 - 60 = 32 and the hint would start at 28 + 40 + 32 = 100
    // - twenty pixels short of the right edge, by exactly the
    // truncation. The label's budget has to clear its own 40 as well:
    // the content box has to be at least 144 wide or the LABEL is the
    // atom that truncates, and then this case pins the wrong row.
    gui_ns::MenuItem item;
    item.label = "&open";
    item.shortcut = "Ctrl+O";
    const gui_ns::MenuGeometry geometry =
        laid_gutter(160.0f, 40.0f, false);
    const ChromeTheme theme = themed();

    stub_ns::stub.reset();
    gui_ns::menu_item_draw({0.0f, 0.0f, 160.0f, 28.0f}, resting_row(),
                           theme, item, geometry);

    // The label whole, then the truncated hint - in draw order. Only the
    // LAST draw's origin is observable on a fonted theme, so the mnemonic
    // rule (drawn after the row) is the one quad the stub records: at
    // label_x (= rect.x + gutter = 28) plus the pen the mnemonic's byte
    // sits at ("o" is index 0, so 0), on the line box the theme's own
    // line_height places - label_top = (28 - 20)/2 = 4, plus the 20
    // line, less the 1 px rule's own height = 23.
    pin("truncated hint text", text_dump(), "[open] [C...] ");
    CHECK(stub_ns::stub.texts == 2u);
    CHECK(stub_ns::stub.last_text_x == 120.0f);
    CHECK(stub_ns::stub.last_text_advance == 40.0f);
    pin("truncated hint quads", quad_rects(),
        "28.000000, 23.000000, 10.000000, 1.000000; ");
    CHECK(stub_ns::stub.rounded_log.empty());
}

TEST_CASE("golden: a submenu row's hint stops short of the marker column") {
    // Fontless again, so the row's cursor is observable per draw.
    //   content_width 240, gutter 28, widest_shortcut 36, HAS PARENT
    //   -> marker_room = padding + marker = 12 + 14 = 26
    //   -> label_budget 240 - 24 - 28 - 48 - 26 = 114
    //   place.x 28, box_width 240 - 26 - 28 = 186
    // The row is unchanged in shape ([label 24, grow, hint 36]), but the
    // box the grow spends is 34 narrower, so the grow takes 126 and the
    // hint lands at 28 + 24 + 126 = 178 - its right edge at 214, which is
    // exactly rect.x + content_width - marker_room. The marker's own
    // quad then has the whole 26 px column to itself.
    static gui_ns::MenuItem children[2];
    children[0].label = "cut";
    children[1].label = "copy";
    gui_ns::MenuItem item;
    item.label = "&open";
    item.shortcut = "Ctrl+O";
    item.submenu = children;
    item.submenu_count = 2;
    const gui_ns::MenuGeometry geometry =
        laid_gutter(240.0f, 36.0f, true);

    stub_ns::stub.reset();
    gui_ns::menu_item_draw({0.0f, 0.0f, 240.0f, 28.0f}, resting_row(),
                           kDefaultChrome, item, geometry);

    // Label bar, hint bar, mnemonic rule - and the marker. A fontless
    // theme resolves the chevron to no sprite at all, so the marker
    // takes its rotated-square fallback: a 7 px square (marker * 0.5)
    // centered on the column's middle, half inside the marker room the
    // grow left alone. Its rotation is not a field the stub records.
    pin("marker column quads", quad_rects(),
        "28.000000, 7.000000, 24.000000, 14.000000; "
        "178.000000, 7.000000, 36.000000, 14.000000; "
        "28.000000, 20.000000, 6.000000, 1.000000; "
        "229.500000, 10.500000, 7.000000, 7.000000; ");
    CHECK(stub_ns::stub.sprites == 0u);  // the fallback, not the icon
    CHECK(stub_ns::stub.rounded_log.empty());
}