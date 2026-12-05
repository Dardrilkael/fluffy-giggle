// The T5 measure suite: include/ws/ui/gui/measure.hpp tested as the pure
// arithmetic it claims to be - no GuiContext, no layout cursor, no draw,
// no stub, no window. FOUR families were rebuilt on this header in T5
// (tab_bar's wrap path, button_row_flow's packing pass, text_wrapped's
// word walk, plus fit_text's truncation measure and the menus' label
// advance), so these cases pin the rules those families now share: the
// font-or-per-byte measure, the greedy word wrap's breaks, and the two
// flow packers.
//
// WHY THE VALUES ARE READ OFF A SYNTHETIC FONT: a glyph advance of
// exactly 10 px for every ASCII character makes every expected number
// arithmetic (a 5-character label measures 50), so a failed assertion
// says "wrap broke", not "the font moved". The fontless expectations are
// byte counts times the theme's own label_char_width, which is the v1
// placeholder's arithmetic the header keeps as its fallback.
//
// THE WRAP EXPECTATIONS ARE HAND-DERIVED, not read off the walk. The
// walk counts SPACES as characters they advance over: a flush spans the
// separator it stopped at ("ab " when "cd" would overflow), and the fit
// test measures the joined run INCLUDING the spaces between words. Both
// are the rules text_wrapped has always ridden - pinned here so a later
// change to the walk cannot quietly "simplify" them away.

#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <ws/ui/gui/measure.hpp>
#include <ws/ui/gui/theme.hpp>

#include <ws/ui/renderer2d.hpp>

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace {

using ws::ui::gui::ChromeTheme;
using ws::ui::gui::kDefaultChrome;
using ws::ui::r2d::Font;
// Glyph is Font's NESTED type, so it gets an alias, not a using-decl.
using Glyph = ws::ui::r2d::Font::Glyph;

// A synthetic bake: every glyph for ASCII 32..126 advances 10 px, so a
// label of n characters measures 10n and a wrapped line's budget is a
// character count. Built once, outside every counted window (the Font
// ctor allocates its shared out-of-line half).
std::array<Glyph, 95> fixed_glyphs() {
    std::array<Glyph, 95> glyphs{};
    for (Glyph& glyph : glyphs) {
        glyph.advance = 10.0f;
    }
    return glyphs;
}

class FixedFont {
public:
    FixedFont()
        : glyphs_(fixed_glyphs()),
          font_(16.0f, 20.0f, glyphs_.data(),
                static_cast<std::uint32_t>(glyphs_.size())) {}

    const Font* get() const { return &font_; }

private:
    std::array<Glyph, 95> glyphs_;  // declared first: initialized first
    Font font_;
};

FixedFont fixed_font;  // one per binary, like the font bake it stands for

ChromeTheme fontless_theme() {
    ChromeTheme theme = kDefaultChrome;
    theme.font = nullptr;
    return theme;
}

ChromeTheme font_theme() {
    ChromeTheme theme = kDefaultChrome;
    theme.font = fixed_font.get();
    return theme;
}

}  // namespace

TEST_CASE("measure_text_line: the theme's own measure, font or estimate") {
    const ChromeTheme fontless = fontless_theme();
    const ChromeTheme fonted = font_theme();

    // Empty is empty either way - and the fontless theme never enters
    // the font at all.
    CHECK(ws::ui::gui::measure_text_line("", fontless) == 0.0f);
    CHECK(ws::ui::gui::measure_text_line("", fonted) == 0.0f);
    CHECK(ws::ui::gui::measure_text_line({}, fonted) == 0.0f);

    // The fontless estimate is per BYTE, not per codepoint: the v1
    // placeholder's arithmetic, kept as the header's fallback.
    CHECK(ws::ui::gui::measure_text_line("abc", fontless) ==
          doctest::Approx(3.0f * fontless.label_char_width));
    // Each byte of a multi-byte codepoint costs one character's worth.
    CHECK(ws::ui::gui::measure_text_line("\xC3\xA9", fontless) ==
          doctest::Approx(2.0f * fontless.label_char_width));

    // The font's honest advance sum, no kerning.
    CHECK(ws::ui::gui::measure_text_line("abcde", fonted) ==
          doctest::Approx(50.0f));
    CHECK(ws::ui::gui::measure_text_line("a cd", fonted) ==
          doctest::Approx(40.0f));

    // A label_display cut measured in place: same bytes, same answer,
    // and no copy on the way (there is nowhere for one to go).
    const std::string_view cut("abcdefgh", 3);
    CHECK(ws::ui::gui::measure_text_line(cut, fonted) ==
          doctest::Approx(30.0f));
}

TEST_CASE("count_wrapped_lines: the greedy break set") {
    const ChromeTheme fonted = font_theme();
    // A 50 px budget at 10 px a character is five characters, spaces
    // included - so "ab cd" (5) fits whole and "ab cd ef" (8) does not.
    const float width = 50.0f;

    CHECK(ws::ui::gui::count_wrapped_lines("", width, fonted) == 0);
    CHECK(ws::ui::gui::count_wrapped_lines("ab", width, fonted) == 1);
    CHECK(ws::ui::gui::count_wrapped_lines("abcd", width, fonted) == 1);
    // The space between words is consumed by the NEXT word's advance, so
    // "ab cd" (5 characters, spaces counted) still fits one 50 px line.
    CHECK(ws::ui::gui::count_wrapped_lines("ab cd", width, fonted) == 1);
    CHECK(ws::ui::gui::count_wrapped_lines("ab cd ef", width, fonted) == 2);
    // The second line packs greedily too: "ef gh" fills it whole.
    CHECK(ws::ui::gui::count_wrapped_lines("ab cd ef gh", width, fonted) ==
          2);
    CHECK(ws::ui::gui::count_wrapped_lines("ab cd ef gh ij", width,
                                           fonted) == 3);

    // A hard '\n' always breaks - three lines, the last one a lone word.
    CHECK(ws::ui::gui::count_wrapped_lines("ab\ncd\ne", width, fonted) == 3);
    // An empty line in the middle counts: the break stands, and the tail
    // after the last break is a line of its own.
    CHECK(ws::ui::gui::count_wrapped_lines("\n\nab", width, fonted) == 3);
    // Text that ENDS on a newline does not gain a phantom empty line.
    CHECK(ws::ui::gui::count_wrapped_lines("ab\n", width, fonted) == 1);

    // A word wider than the whole line rides it alone, WHOLE - never
    // split mid-word: one line of 8 characters, not two of 4.
    CHECK(ws::ui::gui::count_wrapped_lines("abcdefgh", width, fonted) == 1);
    // ...and the NEXT word goes to the line after it, whole.
    CHECK(ws::ui::gui::count_wrapped_lines("abcdefgh ij", width, fonted) ==
          2);

    // A non-positive width keeps the first-word-rides rule: every word
    // stands alone rather than nothing drawing.
    CHECK(ws::ui::gui::count_wrapped_lines("ab cd", 0.0f, fonted) == 2);
    CHECK(ws::ui::gui::count_wrapped_lines("ab cd", -1.0f, fonted) == 2);

    // The fontless theme walks the same ladder with the estimate's
    // arithmetic: 6 px a byte, 40 px budget -> six bytes a line, so
    // "abcdefg" (7 bytes) rides alone and "hij" follows it.
    const ChromeTheme fontless = fontless_theme();
    CHECK(ws::ui::gui::count_wrapped_lines("abcdefg hij", 40.0f,
                                           fontless) == 2);
}

TEST_CASE("each_wrapped_line: the emitted slices are the counted lines") {
    const ChromeTheme fonted = font_theme();
    const float width = 40.0f;
    const std::string_view label = "ab cd efgh ij";

    // The invariant text_wrapped depends on: the visitor's lines, in
    // order, are exactly what the count promised - one walk, two
    // answers, so a reserved row count and a drawn line set cannot
    // drift apart.
    const int counted =
        ws::ui::gui::count_wrapped_lines(label, width, fonted);
    std::vector<std::string> emitted;
    std::vector<float> widths;
    const int walked = ws::ui::gui::each_wrapped_line(
        label, width, fonted,
        [&](std::size_t begin, std::size_t len) {
            emitted.emplace_back(label.substr(begin, len));
            widths.push_back(
                ws::ui::gui::measure_text_line(label.substr(begin, len),
                                               fonted));
        });
    CHECK(walked == counted);
    REQUIRE(emitted.size() == static_cast<std::size_t>(counted));
    REQUIRE(counted == 4);
    CHECK(emitted[0] == "ab ");
    CHECK(emitted[1] == "cd ");
    CHECK(emitted[2] == "efgh ");
    CHECK(emitted[3] == "ij");
    // The flush SPANS the separator the next word stopped at - that
    // trailing space is the rule, not a stray: the cut is before the
    // word that would have overflowed, not after the space it rode on.
    CHECK(emitted[0].back() == ' ');
    CHECK(emitted[1].back() == ' ');
    // Every emitted line but a lone long word fits its budget, and a
    // lone long word rides whole.
    bool any_over = false;
    for (float w : widths) {
        any_over = any_over || w > width;
    }
    CHECK(any_over);  // "efgh " measures 50 - the oversized one
    CHECK(widths[0] <= doctest::Approx(width));
    CHECK(widths[3] <= doctest::Approx(width));

    // A hard break's empty line is emitted (it is a line) and counted
    // (it is one too).
    const std::string_view hard = "ab\n\ncd";
    std::vector<std::string> broken;
    const int broken_count = ws::ui::gui::each_wrapped_line(
        hard, 50.0f, fonted,
        [&](std::size_t begin, std::size_t len) {
            broken.emplace_back(hard.substr(begin, len));
        });
    CHECK(broken_count == 3);
    REQUIRE(broken.size() == 3);
    CHECK(broken[0] == "ab");
    CHECK(broken[1].empty());
    CHECK(broken[2] == "cd");

    // The break offsets address the LABEL, not a copy: every emitted
    // slice is a substr of it, and nothing was built on the way.
    const std::string_view rebuilt(emitted[0]);
    CHECK(rebuilt == label.substr(0, 3));
}

TEST_CASE("plan_flow: the uniform row's closed form") {
    // 300 px of room, 8 px gaps, a 60 px floor: 4 floors + 3 gaps is
    // exactly 264 (the 5th would need 332), so per_line is 4.
    const float avail = 300.0f;
    const float spacing = 8.0f;
    const float floor_w = 60.0f;

    const ws::ui::gui::FlowPlan ten = ws::ui::gui::plan_flow(
        avail, spacing, floor_w, 10);
    CHECK(ten.per_line == 4);
    CHECK(ten.lines == 3);  // 4 + 4 + 2

    // A full line shares the room equally: (300 - 24) / 4 = 69, which
    // is above the floor, so the max() leaves it alone.
    CHECK(ten.each_on_line(4) == doctest::Approx(69.0f));
    // The last line's 2 cells: (300 - 8) / 2 = 146.
    CHECK(ten.each_on_line(2) == doctest::Approx(146.0f));
    // A lone cell takes the whole line.
    CHECK(ten.each_on_line(1) == doctest::Approx(avail));
    // A lone cell in a panel narrower than the floor never shrinks past
    // HALF the floor: the stub, not a zero-width sliver.
    CHECK(ws::ui::gui::plan_flow(20.0f, spacing, floor_w, 1)
              .each_on_line(1) == doctest::Approx(floor_w * 0.5f));
    // A line of nothing answers the floor.
    CHECK(ten.each_on_line(0) == doctest::Approx(floor_w));

    // The count clamps per_line: a row shorter than one floor's worth of
    // buttons still packs exactly its count, one to a line.
    const ws::ui::gui::FlowPlan three =
        ws::ui::gui::plan_flow(avail, spacing, floor_w, 3);
    CHECK(three.per_line == 3);
    CHECK(three.lines == 1);
    const ws::ui::gui::FlowPlan narrow =
        ws::ui::gui::plan_flow(30.0f, spacing, floor_w, 5);
    CHECK(narrow.per_line == 1);
    CHECK(narrow.lines == 5);

    // Nothing to pack is the inert plan, not a divide by zero - and it
    // still carries the caller's inputs, so a query of it answers the
    // room it was given rather than a default that looks like a
    // zero-width line: an empty count has no breaks to report, but a
    // lone cell asked of it still takes the whole line.
    const ws::ui::gui::FlowPlan none =
        ws::ui::gui::plan_flow(avail, spacing, floor_w, 0);
    CHECK(none.lines == 0);
    CHECK(none.per_line == 1);
    CHECK(none.avail == doctest::Approx(avail));
    CHECK(none.floor_w == doctest::Approx(floor_w));
    CHECK(none.each_on_line(1) == doctest::Approx(avail));
    // A line of nothing still answers the floor.
    CHECK(none.each_on_line(0) == doctest::Approx(floor_w));

    // A negative avail clamps to zero rather than packing a negative
    // width of cells.
    const ws::ui::gui::FlowPlan negative =
        ws::ui::gui::plan_flow(-100.0f, spacing, floor_w, 4);
    CHECK(negative.per_line == 1);
    CHECK(negative.lines == 4);
}

TEST_CASE("plan_wrap: the greedy variable-floor packing") {
    const float spacing = 8.0f;
    const float avail = 100.0f;
    // Three floors of 40: 40 + 8 + 40 = 88 fits, + 8 + 40 = 136 does
    // not - so the third opens the next line.
    const float floors[3] = {40.0f, 40.0f, 40.0f};
    const ws::ui::gui::WrapPlan plan =
        ws::ui::gui::plan_wrap(floors, 3, spacing, avail);
    CHECK(plan.lines == 2);
    CHECK(plan.widest == doctest::Approx(40.0f));
    CHECK(plan.pitch == doctest::Approx(40.0f));
    CHECK((plan.opens_line & 1u) == 0u);  // the first always rides
    CHECK((plan.opens_line & 2u) == 0u);  // the second continues
    CHECK((plan.opens_line & 4u) != 0u);  // the third opens a new line

    // Everything fits: one line, no bits set.
    const ws::ui::gui::WrapPlan one_line =
        ws::ui::gui::plan_wrap(floors, 3, spacing, 300.0f);
    CHECK(one_line.lines == 1);
    CHECK(one_line.opens_line == 0u);
    CHECK(one_line.pitch == doctest::Approx(40.0f));

    // The first item ALWAYS rides: an item wider than the whole line
    // stands alone, whole - and the two 40s after it still share the line
    // they start (88 fits in 100).
    const float huge[3] = {500.0f, 40.0f, 40.0f};
    const ws::ui::gui::WrapPlan wide =
        ws::ui::gui::plan_wrap(huge, 3, spacing, avail);
    CHECK(wide.lines == 2);
    CHECK(wide.widest == doctest::Approx(500.0f));
    // The pitch is the widest floor capped by what a line can hold: a
    // 500 px tab in a 100 px strip lays out at 100, not 500.
    CHECK(wide.pitch == doctest::Approx(100.0f));
    CHECK((wide.opens_line & 2u) != 0u);  // the first 40 after the huge
    CHECK((wide.opens_line & 4u) == 0u);  // the second 40 shares it

    // No items is the inert plan: no lines, no pitch, no bits.
    const ws::ui::gui::WrapPlan none =
        ws::ui::gui::plan_wrap(floors, 0, spacing, avail);
    CHECK(none.lines == 0);
    CHECK(none.opens_line == 0u);
    CHECK(none.pitch == 0.0f);
    // A null floor array answers the same nothing rather than reading
    // through it.
    CHECK(ws::ui::gui::plan_wrap(nullptr, 3, spacing, avail).lines == 0);

    // The closing bit is structural, and the caller's cap (kMaxWrapTabs
    // = 32) is what keeps it so: two 40 px tabs share a 100 px line, so
    // every ODD index continues a line and every even one from 2 opens.
    float many[32];
    for (int i = 0; i < 32; ++i) {
        many[i] = 40.0f;
    }
    const ws::ui::gui::WrapPlan capped =
        ws::ui::gui::plan_wrap(many, 32, spacing, avail);
    CHECK(capped.lines == 16);
    CHECK(capped.opens_line == 0x55555554u);  // bits 2, 4, ... 30
    // Index 31 is inside the mask, not past it: the last pair shares the
    // final line, so the highest bit the strip can set is 30.
    CHECK((capped.opens_line & (1u << 30)) != 0u);
    CHECK((capped.opens_line & (1u << 31)) == 0u);
}

TEST_CASE("the three families' arithmetic agrees where it used to differ") {
    // T5 moved these families onto one header. Their answers must not
    // have moved: each case below names the rule a family used to carry
    // privately, and the shared spelling must reproduce it.
    const ChromeTheme fonted = font_theme();

    // button_row_flow's floor: a label of 4 characters plus the row's own
    // 12 px side air at stock padding.
    const float advance = ws::ui::gui::measure_text_line("abcd", fonted);
    CHECK(advance == doctest::Approx(40.0f));
    const float floor = advance + 2.0f * fonted.padding;
    CHECK(floor == doctest::Approx(64.0f));

    // tab_bar's closable floor: the same label plus the x's reserved
    // corner (padding + the 12 px hitbox).
    const float closable = floor + (fonted.padding + 12.0f);
    CHECK(closable == doctest::Approx(88.0f));

    // text_wrapped's budget-to-lines mapping, which is what the flow
    // reserves rows against. A lone word always rides, however wide.
    CHECK(ws::ui::gui::count_wrapped_lines("abcd", floor, fonted) == 1);
    // The same word again overflows the line, so it wraps to a second
    // one - whole, never split mid-word.
    CHECK(ws::ui::gui::count_wrapped_lines("abcd abcd", floor, fonted) ==
          2);

    // And the wrap a fontless theme answers is the estimate's own
    // arithmetic - 6 px a byte, so a 64 px budget holds ten bytes and a
    // 7-byte word rides the line alone.
    const ChromeTheme fontless = fontless_theme();
    CHECK(ws::ui::gui::count_wrapped_lines("abcdefg hij", 64.0f,
                                           fontless) == 2);
}
