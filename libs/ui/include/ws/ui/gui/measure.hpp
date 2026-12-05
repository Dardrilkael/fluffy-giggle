#pragma once

// The pure measurement layer: the arithmetic the layout-bearing widgets
// share, with no GuiContext, no draw, no allocation and no state. A
// widget that reserves its rows before it paints them needs three
// questions answered first - how wide is this label, how many lines does
// it wrap into, and how do N cells share the room - and before this
// header every family answered them in its own spelling: the
// font-or-per-byte measure appeared four times, and the wrap walk and
// the flow packings were private to whichever widget first needed them.
// That is four places a rule could drift apart, and these are the rules
// a golden test only catches after the pixels have already moved.
//
// So: one header, one spelling of each. It is a HEADER rather than
// another TU because every function inlines into its caller - a measure
// from tab_bar's wrap path or a pack from button_row_flow's pass costs
// what the inline code it replaced cost, no more. It lives under
// include/ because a host sizing its own container to a label should not
// have to instantiate a GuiContext to ask. It links only theme.hpp,
// which owns the font pointer and the fontless fallback metric; nothing
// here touches the context, the painters, the stub seam or the renderer,
// so a headless test of this header needs no r2d stub at all.
//
// THE ARITHMETIC IS FROZEN. The golden suite (test_ui_gui_golden.cpp)
// pins the pixel output of every family below, and floating point is not
// associative: the same sum in another order can differ in the last bit,
// and the last bit is a pixel. So where a family had a closed form the
// closed form stays (see plan_flow's note), and where a walk stays a
// walk the walk keeps its order. If you are here to "simplify" one of
// these into the other, the golden suite is the arbiter and it says no.

#include <ws/ui/gui/theme.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace ws::ui::gui {

// --- the measure ------------------------------------------------------------

// The advance of ONE LINE of text in the theme's own terms: the font's
// honest measure when the theme has a font, the v1 per-BYTE estimate
// (each byte, not each codepoint - the placeholder bars' arithmetic) when
// it does not. An empty view measures 0.0f either way, and a fontless
// theme never enters the font at all, so the headless theme costs one
// multiply per label.
//
// A VIEW, never a const char*: a label cut by label_display (the "##" id
// suffix) is a slice of the caller's own buffer, so measuring it in
// place copies nothing, and a view has no null to guard. A caller
// holding a C string builds one - std::string_view(s) measures the
// length once, which the font walk would do anyway.
inline float measure_text_line(std::string_view text,
                               const ChromeTheme& theme) {
    if (text.empty()) {
        return 0.0f;
    }
    if (theme.font == nullptr) {
        return static_cast<float>(text.size()) * theme.label_char_width;
    }
    return theme.font->measure_text(text);
}

// --- the word wrap ----------------------------------------------------------

// The greedy word wrap as a visitor: calls emit(begin, len) once per
// line, in draw order, over `label`'s own bytes, and returns the line
// count. `begin`/`len` address the label itself - no copy, no scratch -
// so a drawing walk composes each slice into its own buffer on the way
// to the painter, and a counting walk passes a visitor that does
// nothing.
//
// THE WALK (the rule every wrapped label rides - the one thing here that
// must never split a word): a word runs to the next space or newline;
// the standing line keeps the word when the joined run still fits
// `max_width`; a hard '\n' always breaks; a space between words is
// consumed by the NEXT word's advance, so it rides inside the joined run
// and never begins one; and a word that BEGINS a line always rides - a
// word wider than the whole line stands alone and whole, never cut
// mid-word. `max_width` of zero or less therefore puts every word on its
// own line rather than returning none: a caller that wants "no wrap"
// passes the whole advance (or a negative width to its own widget, which
// resolves it against the cursor first).
template <typename Emit>
int each_wrapped_line(std::string_view label, float max_width,
                      const ChromeTheme& theme, Emit&& emit) {
    int lines = 0;
    std::size_t line_begin = 0;
    std::size_t scan = 0;  // the walk's position (a word start or a break)
    // One line, either way: the count is the caller's answer and the
    // emit is its pixels. The two can never disagree, because they are
    // the same call - which is the whole reason this is a visitor and
    // not a stored break list (a stored list is one heap block per label
    // per frame).
    const auto emit_line = [&](std::size_t begin, std::size_t len) {
        ++lines;
        emit(begin, len);
    };
    while (scan < label.size()) {
        if (label[scan] == '\n') {
            // A hard break: flush the standing line (maybe empty), the
            // next line starts past the newline.
            emit_line(line_begin, scan - line_begin);
            line_begin = ++scan;
            continue;
        }
        if (label[scan] == ' ') {
            // A separator: advance (the space stays INSIDE the joined
            // run - the flush spans it - and never begins a word).
            ++scan;
            continue;
        }
        // A word at `scan`: its end is the next space or newline.
        std::size_t word_end = scan;
        while (word_end < label.size() && label[word_end] != ' ' &&
               label[word_end] != '\n') {
            ++word_end;
        }
        const bool fits =
            scan == line_begin ||
            measure_text_line(label.substr(line_begin, word_end - line_begin),
                             theme) <= max_width;
        if (fits) {
            scan = word_end;  // keep the word
            continue;
        }
        // The next word would overflow: flush the standing line, the new
        // one starts at THIS word (the space it rode on stays out of the
        // flush - the cut is before it).
        emit_line(line_begin, scan - line_begin);
        line_begin = scan;
    }
    // The tail: whatever stands after the last break, even a lone word.
    // An empty tail means the text ENDED on a '\n'.
    if (line_begin < label.size()) {
        emit_line(line_begin, label.size() - line_begin);
    }
    return lines;
}

// The count alone: how many lines `label` wraps into, and nothing else.
// This is the answer a flow reserves its rows against, so it runs first
// (pass 0), and the drawing walk runs after over the SAME code - the
// reserved count and the drawn lines are the same walk, in the same
// order, by construction.
inline int count_wrapped_lines(std::string_view label, float max_width,
                               const ChromeTheme& theme) {
    return each_wrapped_line(label, max_width, theme,
                             [](std::size_t, std::size_t) { (void)0; });
}

// --- the flow packers -------------------------------------------------------
// Two packers, not one, because the two families ask different
// questions. A button row is UNIFORM: every cell has the same floor, so
// the line breaks fall out of a closed form and each line then shares
// its room equally. A wrapping tab strip is VARIABLE: each tab's floor is
// its own label's measure, so the breaks come from a greedy walk. One
// function with a mode flag would lie about the arithmetic, and - as
// plan_flow's note says - the closed form is not safely replacable by
// the walk anyway.

// The uniform-cell plan for `count` cells at `floor_w` in `avail`.
struct FlowPlan {
    float avail = 0.0f;    // the line's usable width, px (clamped >= 0)
    float spacing = 0.0f;  // the gap between two cells sharing a line
    float floor_w = 0.0f;  // the width one cell never shrinks below
    int per_line = 1;       // cells on a FULL line, 1..count
    int lines = 0;          // the lines the plan took (0 for no cells)

    // One line's shared cell width - a full line's and the last partial
    // line's alike: the line's room minus its inter-cell gaps, divided
    // among its cells, so a full line has no ragged right edge. Never
    // below HALF the floor, so a lone cell in a panel narrower than the
    // floor still paints a grabbable stub instead of a zero-width
    // sliver. `on_line` of 0 or less has no line to share and answers
    // the floor itself.
    float each_on_line(int on_line) const {
        if (on_line <= 0) {
            return floor_w;
        }
        const float gaps = static_cast<float>(on_line - 1) * spacing;
        return std::max(floor_w * 0.5f,
                        (avail - gaps) / static_cast<float>(on_line));
    }
};

// THE CLOSED FORM STAYS. The largest n whose n floors and n-1 gaps fit
// inside avail is n <= (avail + spacing) / (floor_w + spacing), so
// per_line is that quotient truncated and clamped into [1, count]. That
// is algebraically what the greedy walk below reaches for a uniform row,
// but the two reach it by different float sums, and at a boundary where
// the quotient lands exactly on an integer the last bit can disagree
// about whether the nth cell fits. The golden suite pins this row's
// pixels, so the arithmetic that produced them does not change shape -
// and the packing pass below is still free to keep using it.
inline FlowPlan plan_flow(float avail, float spacing, float floor_w,
                          int count) {
    FlowPlan plan;
    plan.avail = std::max(avail, 0.0f);
    plan.spacing = spacing;
    plan.floor_w = floor_w;
    // Nothing to pack is the INERT plan, not a divide by zero - but it
    // still carries the caller's inputs, so a query of its `avail` or
    // `floor_w` answers what the caller passed rather than a default
    // that looks like a zero-width line. An empty count simply has no
    // line breaks to report (per_line 1, lines 0), and each_on_line
    // still sizes a lone cell off the room it was given.
    if (count <= 0) {
        return plan;  // no cells: no lines, and nothing to divide
    }
    plan.per_line = std::clamp(
        static_cast<int>((plan.avail + spacing) / (floor_w + spacing)), 1,
        count);
    plan.lines = (count + plan.per_line - 1) / plan.per_line;
    return plan;
}

// The variable-floor plan: a wrapping tab strip's line breaks.
struct WrapPlan {
    std::uint32_t opens_line = 0;  // bit i set: item i OPENS a new line
    int lines = 0;                 // the lines the plan took
    float widest = 0.0f;           // the widest floor across all lines
    float pitch = 0.0f;            // min(widest, avail) - the item width
};

// Greedy: take items while the line's total (floors + inter-item
// spacing) stays inside `avail`, and put the rest on the next line. The
// FIRST item of a line always rides, so an item wider than the whole line
// stands alone and whole. The pitch is the widest floor - one pitch
// reads as one strip, and a mixed-pitch row looks broken - capped by what
// a line can hold.
//
// `floors` is the caller's own inline array and `count` its used length.
// The mask is the answer, so count is capped by the CALLER at 32
// (kMaxWrapTabs, the same 32 that makes the bitmask structural rather
// than a magic number); a caller past 32 would set no bit for item 32 and
// the layout would silently stop wrapping, which is why this function
// does not re-clamp - the cap belongs where the warning lives.
inline WrapPlan plan_wrap(const float* floors, int count, float spacing,
                          float avail) {
    WrapPlan plan;
    if (floors == nullptr || count <= 0) {
        return plan;  // no items: no lines, no pitch
    }
    const float room = std::max(avail, 0.0f);
    std::uint32_t opens = 0;
    float used = 0.0f;
    int on_line = 0;
    int lines = 1;
    for (int i = 0; i < count; ++i) {
        const float w = floors[i];
        if (on_line > 0 && used + spacing + w > room) {
            opens |= 1u << static_cast<std::uint32_t>(i);
            on_line = 0;
            used = 0.0f;
            ++lines;
        }
        used += on_line > 0 ? spacing + w : w;
        ++on_line;
    }
    float widest = 0.0f;
    for (int i = 0; i < count; ++i) {
        widest = std::max(widest, floors[i]);
    }
    plan.opens_line = opens;
    plan.lines = lines;
    plan.widest = widest;
    plan.pitch = std::min(widest, room);
    return plan;
}

}  // namespace ws::ui::gui
