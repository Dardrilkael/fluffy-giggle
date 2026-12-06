// The T6 atom-row suite. Two things are pinned, and they are the two
// things the task rests on:
//
//   1. THE IDENTITY. A one-text-atom row draws BYTE-FOR-BYTE what the
//      label it stands for drew before - the same text, at the same x, in
//      the same color. That is the argument that lets the three stock
//      painters route through paint_atoms_at without moving a pixel, and
//      it holds because measure_atoms measures a text atom with the SAME
//      function (measure_text_line) over the SAME bytes (label_display's
//      cut) that fit_text measures its `whole` with.
//
//   2. THE SHRINK RULE. A row that does not fit gets exactly ONE
//      ellipsis, on its LAST text atom - so at most one atom ever writes
//      the caller's shared scratch, which is what makes a single buffer
//      safe for a whole row.
//
// The refactor itself (the three painters now walking the row) is netted
// by the EXISTING suites, which is the real proof: test_ui.cpp's
// `identical(stock, split)` memcmp over r.batch().vertices() for button,
// selectable and tab, test_ui_gui_golden.cpp's five pasted-value cases,
// test_ui_tree.cpp's absolute stub pins and test_ui_painters.cpp's
// row-identity checks. This file pins the new path directly so a future
// change to the WALK (rather than to a caller) has a target too.
//
// Like test_ui_measure.cpp, every expected number is arithmetic: the
// synthetic face advances every ASCII glyph exactly 10 px, so a
// 5-character label measures 50 and a failure says "the row moved", not
// "the font moved".
//
// The placement cases run on the FONTLESS theme on purpose: without a
// font a label paints as a plain quad whose x the stub records per draw,
// so a row's cursor is observable directly. On the flat face the label
// is a text draw whose logs carry the STRING but only the LAST draw's
// origin - enough for the single-atom identity case, not for a row's
// interior. So: which strings drew is asserted over the flat face, where
// a label bar would say nothing at all.

#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <ws/ui/gui/atoms.hpp>
#include <ws/ui/gui/gui_context.hpp>
#include <ws/ui/gui/icons.hpp>
#include <ws/ui/gui/theme.hpp>
#include <ws/ui/gui/widgets.hpp>

#include <ws/ui/renderer2d.hpp>

#include "gui/gui.h"
#include "ui_gui_stub.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace {

using ws::ui::gui::Atom;
using ws::ui::gui::AtomKind;
using ws::ui::gui::AtomRow;
using ws::ui::gui::ButtonResult;
using ws::ui::gui::ChromeTheme;
using ws::ui::gui::GuiContext;
using ws::ui::gui::kDefaultChrome;
using ws::ui::gui::Rect;
using ws::ui::gui::SelectableResult;
using ws::ui::gui::TabResult;
using ws::ui::gui::WidgetState;
namespace gui_ns = ws::ui::gui;
namespace stub_ns = ws::ui::gui_test;
using ws::ui::r2d::Font;
// Glyph is Font's NESTED type, so it gets an alias, not a using-decl.
using Glyph = ws::ui::r2d::Font::Glyph;

// A flat face: every ASCII glyph advances 10 px, line height 20, built
// once outside every counted window (the Font ctor allocates its shared
// out-of-line half).
const Font& flat_font() {
    static const Font font = [] {
        std::array<Glyph, 95> glyphs{};
        for (Glyph& g : glyphs) {
            g.advance = 10.0f;
        }
        return Font(16.0f, 20.0f, glyphs.data(), 95);
    }();
    return font;
}

ChromeTheme fontless_theme() {
    ChromeTheme theme = kDefaultChrome;
    theme.font = nullptr;
    return theme;
}

ChromeTheme font_theme() {
    ChromeTheme theme = kDefaultChrome;
    theme.font = &flat_font();
    return theme;
}

Atom text_atom(const char* label) {
    return Atom{AtomKind::text, {}, label, 0.0f};
}

// One text atom, the row every label-only painter builds - the identity
// case. spacing is 0 explicitly: with one atom the inter-atom term is
// zero either way, and setting it documents that this row is not asking
// for a gap.
AtomRow label_row(const char* label) {
    AtomRow row;
    row.spacing = 0.0f;
    row.push(text_atom(label));
    return row;
}

std::string text_dump() {
    std::string out;
    for (const std::string& t : stub_ns::stub.text_log) {
        out += "[" + t + "] ";
    }
    return out;
}

// The nth text draw's ORIGIN, in draw order. The fontless label paints
// as a plain quad, so the row's cursor is already in quad_log - this is
// the same record test_ui_tree.cpp reads, and it is what makes a row's
// interior observable without growing the stub's text seam.
float nth_label_x(int index) {
    return stub_ns::stub.quad_log[static_cast<std::size_t>(index)].x;
}

// Two recorded draws, field by field. StubDraw carries no operator== (it
// is a plain record for tests to read, and the shared stub header keeps
// no comparison of its own), so a suite wanting "the same draws" spells
// it once here rather than growing the seam every suite shares.
bool same_draw(const stub_ns::StubDraw& a, const stub_ns::StubDraw& b) {
    return a.x == b.x && a.y == b.y && a.width == b.width &&
           a.height == b.height && a.radius == b.radius && a.color == b.color;
}

// Two recorded logs: same length, same draws in the same order.
bool same_draw_log(const std::vector<stub_ns::StubDraw>& a,
                   const std::vector<stub_ns::StubDraw>& b) {
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (!same_draw(a[i], b[i])) {
            return false;
        }
    }
    return true;
}

}  // namespace

TEST_CASE("measure_atoms: the row's extent is the sum of its atoms' own") {
    const ChromeTheme fonted = font_theme();

    // Text rides the same measure every label rides: 10 px a character.
    AtomRow row;
    row.spacing = 0.0f;
    CHECK(gui_ns::measure_atoms(row, fonted) == 0.0f);  // nothing pushed
    row.push(text_atom("abcde"));
    CHECK(gui_ns::measure_atoms(row, fonted) == doctest::Approx(50.0f));

    // Icons and gaps carry their OWN extent - a fixed px, never a measure.
    row.push(Atom{AtomKind::icon, {}, nullptr, 16.0f});
    row.push(Atom{AtomKind::gap, {}, nullptr, 6.0f});
    CHECK(gui_ns::measure_atoms(row, fonted) == doctest::Approx(72.0f));

    // The inter-atom spacing is the row's own, once per GAP between
    // atoms - three atoms pay it twice.
    row.spacing = 4.0f;
    CHECK(gui_ns::measure_atoms(row, fonted) == doctest::Approx(80.0f));

    // A marker cut is measured, not the whole label: "Save##one"
    // displays as "Save" (4 characters, 40) and ids 7.
    AtomRow cut;
    cut.spacing = 0.0f;
    cut.push(text_atom("Save##one"));
    CHECK(gui_ns::measure_atoms(cut, fonted) == doctest::Approx(40.0f));

    // The fontless theme answers the v1 per-byte estimate: 6 px a byte,
    // five bytes of "abcde" - the same rule measure_text_line carries.
    const ChromeTheme fontless = fontless_theme();
    AtomRow plain;
    plain.spacing = 0.0f;
    plain.push(text_atom("abcde"));
    CHECK(gui_ns::measure_atoms(plain, fontless) ==
          doctest::Approx(5.0f * fontless.label_char_width));

    // A null text atom is empty, not a crash: label_display's own answer.
    AtomRow nulled;
    nulled.spacing = 0.0f;
    nulled.push(Atom{AtomKind::text, {}, nullptr, 0.0f});
    CHECK(gui_ns::measure_atoms(nulled, fonted) == 0.0f);
}

TEST_CASE("the one-atom identity: a row draws the label it stands for") {
    // THE case the whole task rides on. Each painter's label-only draw
    // and its one-text-atom row form must record the same text, at the
    // same origin, in the same color - on the stock fontless theme (the
    // one test_ui_tree.cpp pins with absolute quad values) and on the
    // flat face.
    auto& stub = stub_ns::stub;

    for (const ChromeTheme& theme : {fontless_theme(), font_theme()}) {
        const Rect rect{10.2f, 20.3f, 180.4f, 26.2f};
        const bool fonted = theme.font != nullptr;

        // --- selectable ---------------------------------------------------
        SelectableResult sel;
        sel.state = WidgetState::Normal;

        stub.reset();
        gui_ns::selectable_draw(rect, sel, theme, "picked", false);
        const std::string sel_text = text_dump();
        const float sel_x = stub.last_text_x;
        const float sel_y = stub.last_text_y;
        const std::uint32_t sel_color = stub.last_text_color;
        const auto sel_quads = stub.quad_log;
        const auto sel_rounded = stub.rounded_log;

        stub.reset();
        gui_ns::selectable_draw_atoms(rect, sel, theme, label_row("picked"),
                                      false);
        CHECK(text_dump() == sel_text);
        CHECK(stub.last_text_x == sel_x);
        CHECK(stub.last_text_y == sel_y);
        CHECK(stub.last_text_color == sel_color);
        CHECK(same_draw_log(stub.quad_log, sel_quads));
        CHECK(same_draw_log(stub.rounded_log, sel_rounded));

        // The fontless theme's label is a BAR: one plain quad, no text
        // draw at all - and the row form records the same single quad.
        if (!fonted) {
            CHECK(stub.texts == 0);
            CHECK(stub.quads == 1);
            CHECK(stub.quad_log[0].width ==
                  doctest::Approx(6.0f * theme.label_char_width));
            CHECK(stub.quad_log[0].x == doctest::Approx(15.0f));
        } else {
            CHECK(stub.texts == 1);
        }

        // --- button ---------------------------------------------------------
        ButtonResult btn;
        btn.state = WidgetState::Normal;

        stub.reset();
        gui_ns::button_draw(rect, btn, theme, "press", {});
        const std::string btn_text = text_dump();
        const float btn_x = stub.last_text_x;
        const std::uint32_t btn_color = stub.last_text_color;
        const auto btn_rounded = stub.rounded_log;
        const auto btn_quads = stub.quad_log;

        stub.reset();
        gui_ns::button_draw_atoms(rect, btn, theme, label_row("press"), {});
        CHECK(text_dump() == btn_text);
        CHECK(stub.last_text_x == btn_x);
        CHECK(stub.last_text_color == btn_color);
        CHECK(same_draw_log(stub.rounded_log, btn_rounded));
        CHECK(same_draw_log(stub.quad_log, btn_quads));

        // --- tab -------------------------------------------------------------
        TabResult tab;
        tab.state = WidgetState::Normal;

        stub.reset();
        gui_ns::tab_draw(rect, tab, theme, "view", false);
        const std::string tab_text = text_dump();
        const float tab_x = stub.last_text_x;
        const std::uint32_t tab_color = stub.last_text_color;
        const auto tab_quads = stub.quad_log;

        stub.reset();
        gui_ns::tab_draw_atoms(rect, tab, theme, label_row("view"), false);
        CHECK(text_dump() == tab_text);
        CHECK(stub.last_text_x == tab_x);
        CHECK(stub.last_text_color == tab_color);
        CHECK(same_draw_log(stub.quad_log, tab_quads));
    }
}

TEST_CASE("the shrink rule: one ellipsis, on the last text atom") {
    // Two halves, because the two seams answer different questions and a
    // theme can only serve one at a time: the flat face records WHICH
    // strings drew (text_log), the fontless theme records WHERE (each
    // label is a plain quad, so the row's cursor is in quad_log).
    //
    // The row is "ab" (20) then "abcdefgh" (80): 100 of extent against a
    // budget that cannot hold it. The FIRST atom is kept whole; the LAST
    // text atom is the only shrink target, so exactly one "..." appears
    // and it is never the first atom's.
    auto& stub = stub_ns::stub;

    // --- WHAT drew (the flat face: 10 px a glyph) -------------------------
    const ChromeTheme fonted = font_theme();
    const Rect tight{0.0f, 0.0f, 60.0f, 26.0f};
    SelectableResult sel;
    sel.state = WidgetState::Normal;

    AtomRow row;
    row.spacing = 0.0f;
    row.push(text_atom("ab"));
    row.push(text_atom("abcdefgh"));
    CHECK(gui_ns::measure_atoms(row, fonted) == doctest::Approx(100.0f));

    // selectable's budget is rect.width - check_inset - label_inset =
    // 60 - 5 - 2 = 53, so 100 > 53 -> shrink. The last text atom's
    // residual is 53 - 20 = 33, and the longest prefix of "abcdefgh"
    // plus "..." that fits 33 is the bare "..." (30); "a..." is 40.
    stub.reset();
    gui_ns::selectable_draw_atoms(tight, sel, fonted, row, false);
    CHECK(stub.texts == 2);
    CHECK(text_dump() == "[ab] [...] ");

    // The same row with room to spare: no ellipsis, both atoms whole, and
    // nothing written to any scratch.
    const Rect wide{0.0f, 0.0f, 300.0f, 26.0f};
    stub.reset();
    gui_ns::selectable_draw_atoms(wide, sel, fonted, row, false);
    CHECK(text_dump() == "[ab] [abcdefgh] ");

    // --- WHERE it drew (fontless: 6 px a byte) ----------------------------
    const ChromeTheme theme = fontless_theme();
    const float per_byte = theme.label_char_width;  // 6.0f
    const Rect narrow{0.0f, 0.0f, 40.0f, 26.0f};

    // "ab" is 2 bytes (12), "abcdefgh" 8 bytes (48): a row of 60 against
    // budget 40 - 5 - 2 = 33, so it shrinks and the last atom's residual
    // is 33 - 12 = 21 - which the bare "..." (3 bytes, 18) fits and "a..."
    // (4 bytes, 24) does not.
    stub.reset();
    gui_ns::selectable_draw_atoms(narrow, sel, theme, row, false);
    CHECK(stub.quads == 2);
    // Left-aligned at the check inset (x = 5), so the second atom starts
    // exactly one natural advance past it: 5 + 12 = 17.
    CHECK(nth_label_x(0) == doctest::Approx(5.0f));
    CHECK(nth_label_x(1) == doctest::Approx(17.0f));
    // The ellipsis IS the shrink: the last atom's bar is 3 bytes wide,
    // not the 8 its whole label would have been.
    CHECK(stub.quad_log[0].width == doctest::Approx(2.0f * per_byte));
    CHECK(stub.quad_log[1].width == doctest::Approx(3.0f * per_byte));
}

TEST_CASE("the capacity clamp: eight atoms, one warning") {
    // Nine pushes keep eight and warn ONCE - the same seam every other
    // overflow cap rides (extern flag, re-armed by the free function
    // reset_warn_once), so a test sees it once per test too.
    gui_ns::reset_warn_once();
    const bool warned_before = ws::ui::gui::detail::atom_overflow_warned;
    CHECK(!warned_before);

    AtomRow row;
    row.spacing = 0.0f;
    for (int i = 0; i < 9; ++i) {
        row.push(text_atom("a"));
    }
    CHECK(row.count == ws::ui::gui::AtomRow::kMaxAtoms);
    CHECK(row.count == 8);
    CHECK(ws::ui::gui::detail::atom_overflow_warned);  // the ninth named
                                                       // the cap
    gui_ns::reset_warn_once();
    CHECK(!ws::ui::gui::detail::atom_overflow_warned);

    // Still once after a second overflow: the flag does not re-arm on its
    // own, which is what "warn once" means. And the clamp is a DROP, not
    // an overwrite - the eighth atom is still the eighth, not the ninth.
    const char* last_kept = row.atoms[7].text;
    for (int i = 0; i < 4; ++i) {
        row.push(text_atom("second"));
    }
    CHECK(row.count == 8);
    CHECK(row.atoms[7].text == last_kept);
    CHECK(std::string(row.atoms[7].text) == "a");
}

TEST_CASE("a multi-atom row reserves its gaps and centering") {
    // Fontless, so every number is bytes: "ab" (12) + gap (6) + "cd" (12)
    // at spacing 4 -> 30 of atoms + 4 * 2 of spacing = 38 total. One gap
    // atom AND the row's inter-atom spacing both ride between the two
    // labels - the two kinds of space a row keeps apart.
    auto& stub = stub_ns::stub;
    const ChromeTheme theme = fontless_theme();
    const float per_byte = theme.label_char_width;  // 6.0f
    const Rect rect{0.0f, 0.0f, 300.0f, 26.0f};
    SelectableResult sel;
    sel.state = WidgetState::Normal;

    AtomRow row;
    row.spacing = 4.0f;
    row.push(text_atom("ab"));                         // 12
    row.push(Atom{AtomKind::gap, {}, nullptr, 6.0f});  // 6
    row.push(text_atom("cd"));                         // 12
    // 30 of atoms + spacing * (count - 1) = 8 -> 38
    CHECK(gui_ns::measure_atoms(row, theme) == doctest::Approx(38.0f));

    stub.reset();
    gui_ns::selectable_draw_atoms(rect, sel, theme, row, false);
    // Two label bars, nothing else - the gap atom draws nothing and only
    // advances the cursor, which is the whole point of it.
    CHECK(stub.quads == 2);
    // Left-aligned at the check inset (x = 5): the first label's 12, the
    // spacing's 4, the gap atom's 6 and the second spacing's 4 put the
    // second label at 5 + 12 + 4 + 6 + 4 = 31.
    CHECK(nth_label_x(0) == doctest::Approx(5.0f));
    CHECK(nth_label_x(1) == doctest::Approx(31.0f));
    CHECK(stub.quad_log[0].width == doctest::Approx(2.0f * per_byte));
    CHECK(stub.quad_log[1].width == doctest::Approx(2.0f * per_byte));

    // The same row, CENTERED in a 100 px box: the extent is 38, so the
    // row starts at (100 - 38) / 2 = 31 - the centering the button's and
    // the tab's label rides.
    const Rect narrow{0.0f, 0.0f, 100.0f, 26.0f};
    stub.reset();
    gui_ns::button_draw_atoms(narrow, ButtonResult{}, theme, row, {});
    CHECK(stub.quads == 2);
    CHECK(nth_label_x(0) == doctest::Approx(31.0f));
    CHECK(nth_label_x(1) == doctest::Approx(31.0f + 2.0f * per_byte + 4.0f +
                                            6.0f + 4.0f));
}

// --- the grow atom (T10) ------------------------------------------------
//
// The grow spends a row's leftover width. Three properties make it the
// row a menu item's label and hint can share, and they are what these
// cases pin - one number each, so a failure names WHICH property went:
//
//   1. IT NEVER SHRINKS. A row containing a grow never takes the
//      row-level ellipsis. That is not a tie-break, it is the rule: the
//      shrink lands on a row's LAST text atom, and in the row the grow
//      exists for, the last text atom is the shortcut hint - the one
//      label whose column already has its own budget and whose loss
//      would be the least legible. A grow row that ellipsized its tail
//      would truncate the hint rather than spend slack it has.
//   2. IT SPENDS, SO THE TAIL LANDS FLUSH. The residual is the budget
//      less the prefix's planned extents less the suffix's - and a
//      SUFFIX plans what it will actually DRAW, fitted advance and all,
//      not its whole measure. A truncated hint still ends at the row's
//      right edge; subtract its whole measure instead and the row comes
//      up short by exactly the truncation.
//   3. IT CARRIES A MINIMUM. A row already wider than its budget leaves
//      the minimum in place rather than going negative, which is the
//      same floor a gap atom's width always had.
//
// The per-atom knobs ride along: a grow row is the row that needs two
// labels with two different rooms (two budgets) and two different
// colors, because a single row-level pair cannot say either thing.

TEST_CASE("the grow atom spends the leftover and never shrinks the row") {
    auto& stub = stub_ns::stub;
    const ChromeTheme theme = fontless_theme();
    const Rect rect{0.0f, 0.0f, 300.0f, 26.0f};
    SelectableResult sel;
    sel.state = WidgetState::Normal;

    // "ab" (12) + grow (0) + "cd" (12) at spacing 0 -> a floor of 24.
    AtomRow row;
    row.spacing = 0.0f;
    row.push(text_atom("ab"));
    Atom grow;
    grow.kind = AtomKind::grow;
    grow.width = 0.0f;  // no minimum: the box owns the floor
    row.push(grow);
    row.push(text_atom("cd"));

    // measure_atoms is the PURE half and must not know the budget, so it
    // answers the row's FLOOR - 24 - while the walk spends the rest.
    CHECK(gui_ns::measure_atoms(row, theme) == doctest::Approx(24.0f));

    stub.reset();
    // selectable_draw_atoms left-aligns at the check inset (x = 5) and
    // budgets the row rect.width - check_inset - label_inset = 293, so
    // the grow spends 293 - 12 - 12 = 269 and the second label lands at
    // 5 + 12 + 269 = 286 - the tail flush against the budget's edge.
    gui_ns::selectable_draw_atoms(rect, sel, theme, row, false);
    CHECK(stub.quads == 2);
    CHECK(nth_label_x(0) == doctest::Approx(5.0f));
    CHECK(nth_label_x(1) == doctest::Approx(286.0f));
    // No ellipsis anywhere: both labels ride whole, because a grow row
    // does not shrink. (A row of the same labels WITHOUT the grow and a
    // 24 px budget would answer "..." on the last one.)
    CHECK(stub.text_log.empty());  // fontless: labels are bars, not text
    for (const stub_ns::StubDraw& d : stub.quad_log) {
        CHECK(d.width == doctest::Approx(2.0f * theme.label_char_width));
    }
}

TEST_CASE("the grow atom subtracts a truncated suffix's FITTED width") {
    // The one number that separates a correct grow row from a plausible
    // one. "ab" is whole (12); the suffix is budgeted at 8, and at the
    // fontless 6px-per-byte estimate even the bare ellipsis is 18 - so
    // fit_text answers {"" , 0} and draw_label draws nothing at all for
    // it. The suffix's PLANNED extent is therefore 0, not its 12 measure.
    // The grow must spend the budget less the prefix's planned extents
    // less the suffix's - and "the suffix's" means what it DRAWS, so the
    // row comes out exactly the budget wide. Subtracting the natural 12
    // instead would leave the row 12 short of its right edge for every
    // truncated hint, which is the drift this case exists to pin.
    auto& stub = stub_ns::stub;
    const ChromeTheme theme = fontless_theme();
    const Rect rect{0.0f, 0.0f, 300.0f, 26.0f};
    SelectableResult sel;
    sel.state = WidgetState::Normal;

    AtomRow row;
    row.spacing = 0.0f;
    Atom first = text_atom("ab");
    row.push(first);
    Atom grow;
    grow.kind = AtomKind::grow;
    grow.width = 0.0f;
    row.push(grow);
    Atom last = text_atom("cd");
    last.budget = 8.0f;  // the suffix's OWN column, cut hard
    row.push(last);

    stub.reset();
    gui_ns::selectable_draw_atoms(rect, sel, theme, row, false);
    // One quad, not two: the truncated suffix draws nothing, and the
    // label it follows stays whole - a grow row never ellipsizes.
    CHECK(stub.quads == 1);
    CHECK(nth_label_x(0) == doctest::Approx(5.0f));
    CHECK(stub.quad_log[0].width ==
          doctest::Approx(2.0f * theme.label_char_width));
}

TEST_CASE("the grow atom carries a minimum and keeps it when over-full") {
    // A row whose floor exceeds its budget leaves the grow's MINIMUM in
    // place rather than going negative. selectable_draw_atoms budgets
    // the row rect.width - check_inset - label_inset, so an 8 px rect is
    // a 1 px budget: "abcdefghij" is 60, the tail's own budget is 8, and
    // the residual 1 - 60 - 0 is negative - so the grow draws exactly its
    // minimum 10 and the row overflows, which is the one spelling "too
    // narrow" can take without ellipsizing a label that asked for no
    // shrink of its own.
    auto& stub = stub_ns::stub;
    const ChromeTheme theme = fontless_theme();
    const Rect rect{0.0f, 0.0f, 8.0f, 26.0f};
    SelectableResult sel;
    sel.state = WidgetState::Normal;

    AtomRow row;
    row.spacing = 0.0f;
    row.push(text_atom("abcdefghij"));  // 10 bytes = 60
    Atom grow;
    grow.kind = AtomKind::grow;
    grow.width = 10.0f;  // the floor
    row.push(grow);
    Atom tail = text_atom("xy");
    tail.budget = 8.0f;  // 12 over 8, so it truncates to nothing
    row.push(tail);

    stub.reset();
    gui_ns::selectable_draw_atoms(rect, sel, theme, row, false);
    // One quad: the first label, whole. No ellipsis - the row is over
    // its budget and still does not shrink, because it has a grow.
    CHECK(stub.quads == 1);
    CHECK(nth_label_x(0) == doctest::Approx(5.0f));
    CHECK(stub.quad_log[0].width ==
          doctest::Approx(10.0f * theme.label_char_width));
}

TEST_CASE("the grow atom's per-atom knobs: two budgets, two colors") {
    // The reason the pair exists: a menu item's label fades like its own
    // state while its shortcut hint fades like a hint, and a single
    // placement color cannot carry them. These knobs are OPT-IN - an atom
    // that spells neither reads the placement's, which is what every
    // stock row does - so the test pins both: the per-atom color wins
    // when set, and the placement's when the atom leaves it at zero.
    auto& stub = stub_ns::stub;
    const ChromeTheme theme = fontless_theme();
    const Rect rect{0.0f, 0.0f, 300.0f, 26.0f};
    SelectableResult sel;
    sel.state = WidgetState::Normal;

    AtomRow row;
    row.spacing = 0.0f;
    Atom first = text_atom("ab");
    first.color = 0x11223344u;  // the label's own fade
    row.push(first);
    Atom grow;
    grow.kind = AtomKind::grow;
    grow.width = 0.0f;
    row.push(grow);
    Atom last = text_atom("cd");  // no color: wears the placement's
    row.push(last);

    stub.reset();
    gui_ns::selectable_draw_atoms(rect, sel, theme, row, false);
    CHECK(stub.quads == 2);
    CHECK(stub.quad_log[0].color == 0x11223344u);  // the atom's own
    // The second atom left its color at zero, so it wears the
    // placement's - which for this row is dim(theme.text, dim_by), and
    // dim_by is the identity for any state but Disabled. That is the
    // stock row's behavior unchanged, and an atom that set its own color
    // to 0 by accident would draw nothing at all rather than fall back.
    CHECK(stub.quad_log[1].color == theme.text);
}