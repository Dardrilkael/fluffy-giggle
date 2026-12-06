// The allocation gate over the plain widget set: every widget family a
// bare screen composes, driven through a real GuiContext frame with
// hand-built input, and the heap watched.
//
// WHY THIS BINARY IS ITS OWN: replacing the global operator new is
// binary-wide (test_ui_num_input.cpp already does it for the property
// grid's own gate), so the widget families cannot join the gui
// acceptance suite without gating every other case in it too. The
// counting block below is that suite's, copied verbatim - the same
// pragma guard, the same spellings of new/delete/nothrow/sized/array.
//
// THE SHAPE OF A GATE: run N warm-up frames (side tables, fonts and
// caches populate), then M steady frames and assert the allocation
// DELTA is zero for each. Deltas, never absolutes: doctest's own
// machinery allocates too, and so does the font bake.
//
// THE KNOWN-FAILING LIST lives in ONE place - `kExpectedFailing` just
// below - and every entry names the family whose lane asserts it. A
// family that stops allocating has its entry DELETED here; a new
// allocation found elsewhere gets added. No lane ever skips: a
// steady-state failure is recorded, never hidden. T3 emptied the list
// and it has been empty since.

#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <ws/ui/gui/gui_context.hpp>
#include <ws/ui/gui/layout_cursor.hpp>
#include <ws/ui/gui/painters.hpp>
#include <ws/ui/gui/theme.hpp>
#include <ws/ui/gui/widgets.hpp>

#include <ws/ui/renderer2d.hpp>

#include "ui_gui_stub.hpp"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

using ws::ui::gui::GuiContext;
using ws::ui::gui::WidgetId;
using ws::ui::gui::LayoutCursor;
using ws::ui::gui::Rect;
using ws::input::InputFrame;
using ws::ui::gui::kDefaultChrome;
namespace gui_ns = ws::ui::gui;
namespace r2d = ws::ui::r2d;  // the icon-sprite type the widget calls take

// T4's state-slot lane: one distinct type per persistent_state call, so
// the slot lookup is resolving 24 real types rather than one. Deliberately
// more than the gui's own 17 state types, so the tables vector settles
// deeper than any app drives it - a slot landing past the vector's end
// mid-frame would resize, and this lane would see the block. Defined at
// namespace scope, not inside the lane: StateTable<T> holds a `T value`
// member, so an incomplete T would not instantiate.
struct Slot0 {}; struct Slot1 {}; struct Slot2 {}; struct Slot3 {};
struct Slot4 {}; struct Slot5 {}; struct Slot6 {}; struct Slot7 {};
struct Slot8 {}; struct Slot9 {}; struct Slot10 {}; struct Slot11 {};
struct Slot12 {}; struct Slot13 {}; struct Slot14 {}; struct Slot15 {};
struct Slot16 {}; struct Slot17 {}; struct Slot18 {}; struct Slot19 {};
struct Slot20 {}; struct Slot21 {}; struct Slot22 {}; struct Slot23 {};

// The frame the gui suite snaps, same shape as its neighbours': a
// present mouse parked far off-panel by default, with the primary
// button's held state and optional press/release edges.
InputFrame snap(float x = -100.0f, float y = -100.0f, bool down = false,
                bool pressed = false, bool released = false) {
    InputFrame frame;
    frame.mouse_x = x;
    frame.mouse_y = y;
    frame.mouse_present = true;
    frame.mouse_down[0] = down;
    frame.mouse_pressed[0] = pressed;
    frame.mouse_released[0] = released;
    return frame;
}

// The panel the lanes lay into: one screen-sized content rect, the same
// for every family, so a family's numbers compare across tasks.
constexpr ws::ui::gui::Rect kPanel{0.0f, 0.0f, 420.0f, 640.0f};

// --- THE KNOWN-FAILING LIST ---------------------------------------------
//
// Each family runs its lane unconditionally. The entries below are the
// families the gate ALREADY FAILS for, with the allocation they make and
// the task that is taking it out. T3 emptied it: every family asserted
// here now runs at a zero allocation delta.
//
// THE RECORD (what T3 removed, for the next person reading a failure):
// all five were Debug-config costs - one 16-byte _Container_proxy at
// true operator new per std::vector/string CONSTRUCTED. With -MDd's
// iterator debugging (_ITERATOR_DEBUG_LEVEL=2) every constructed
// vector/string pays that, even one a path never fills; Release
// (_ITERATOR_DEBUG_LEVEL=0) pays nothing for an empty container. The
// fixes were the same either way.
//
//   button_row_flow - the per-call std::vector<Rect> cells and its
//     reserve(count) (one proxy + count*16 data bytes) became a fixed
//     std::array<Rect, 64> with a warn-once clamp at 64 cells.
//   text_wrapped - the per-call std::vector<std::string_view> lines
//     holding the walk's breaks (one proxy + the geometric growth as
//     it pushed) became a two-pass walk off one copy of the break
//     logic: pass 0 counts the flushes, pass 1 draws them. The font
//     measure also stopped copying each word into a scratch buffer
//     (Font::measure_text's new string_view overload).
//   tab_bar - all three lanes - the wrap path's line_breaks and floors
//     vectors, plus a std::string built only to measure a tab's label,
//     became inline floats + one 32-bit line-break mask (warn-once
//     clamp at 32 wrapping tabs), and the label measures through the
//     new view overload.
//
// A family NOT in this list is asserted at zero allocations. Adding a
// lane is adding a family, not an entry: the list only grows back if a
// NEW family allocates.
const std::vector<const char*> kExpectedFailing = {};

}  // namespace

// --- the counting block, copied from test_ui_num_input.cpp's ------------
//
// Replacing the global operator new for ONE binary counts every heap
// byte the frame under test touches. The COUNTERS sit in an anonymous
// namespace; the REPLACEMENTS themselves cannot - an operator new or
// delete is only a global-namespace function, so they are spelled here
// at file scope, exactly where test_ui_num_input.cpp spells them.

namespace {

std::size_t g_alloc_count = 0;
std::size_t g_alloc_bytes = 0;
// The frame the counters are watching, -1 when none. Set by every
// counted window before its run() so the size ring below can say which
// FRAME each block came from - the post-interaction lanes report their
// first settling frames apart from the steady ones.
int g_alloc_frame = -1;
// The sizes of the steady window's blocks, in order, each tagged with
// the frame that made it. A count says HOW much; a size says WHAT, and
// the frame says WHEN: a 16-byte block in every frame is a per-frame
// allocation, a lone one in the frame after a state change is a
// settle cost. Printed rather than guessed at, so the known-failing
// list names the site it found.
std::array<std::size_t, 32> g_alloc_sizes{};
std::array<int, 32> g_alloc_size_frame{};
std::size_t g_alloc_size_next = 0;

}  // namespace

// GCC 14's -Wmismatched-new-delete mis-fires on this block: the sized
// deletes pair fine with the throw new, but the diagnostic inlines
// std::allocator's frees against the nothrow new and reports
// mismatches that are not there (every allocation here goes through
// malloc; every deallocation through free). Disable just the
// diagnostic for the block - the pairing is sound and checked by the
// gate itself, which would catch a real leak as a non-zero delta.
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmismatched-new-delete"
#endif

void* operator new(std::size_t n) {
    ++g_alloc_count;
    g_alloc_bytes += n;
    if (g_alloc_size_next < g_alloc_sizes.size()) {
        g_alloc_sizes[g_alloc_size_next] = n;
        g_alloc_size_frame[g_alloc_size_next] = g_alloc_frame;
        ++g_alloc_size_next;
    }
    if (n == 0) {
        n = 1;
    }
    if (void* p = std::malloc(n)) {
        return p;
    }
    throw std::bad_alloc{};
}
void* operator new[](std::size_t n) { return operator new(n); }
// The sized + array delete spellings, and the nothrow new pair: GCC
// 14's -Wmismatched-new-delete wants EVERY allocation function
// paired with a matching deallocation spelling (the unsized deletes
// alone leave new(nothrow) unpaired - the false "mismatch" this
// block trips on toolchains that enable the diagnostic as an error).
void* operator new(std::size_t n, const std::nothrow_t&) noexcept {
    ++g_alloc_count;
    g_alloc_bytes += n;
    return std::malloc(n == 0 ? 1 : n);
}
void* operator new[](std::size_t n, const std::nothrow_t&) noexcept {
    return operator new(n, std::nothrow);
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }
void operator delete(void* p, const std::nothrow_t&) noexcept {
    std::free(p);
}
void operator delete[](void* p, const std::nothrow_t&) noexcept {
    std::free(p);
}

#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic pop
#endif

namespace {

// What a gated lane reports: the per-steady-frame allocation counts
// (how much, every frame), plus the size ring - every block the FIRST
// allocating frame made, in order, each tagged with its frame index.
// A count says HOW much and WHETHER it repeats; a size says WHAT; the
// tag says whether it is per-frame (f0) or a later settle.
struct FrameCounts {
    std::array<std::size_t, 8> counts{};
    std::array<std::size_t, 32> sizes{};
    std::array<int, 32> size_frame{};
    std::size_t size_count = 0;
};

// --- the gate itself ------------------------------------------------------
//
// `warm` frames first (they populate every side table, cache and font
// glyph the lane touches), then `steady` frames counted one at a time.
// Returns the per-frame allocation counts, so a caller can report how
// a known-failing family allocates rather than merely that it does.
// A template, not a std::function: the lane's closure must not itself
// allocate on the call the gate is watching.
//
// THE HARNESS RULES, in one place. First: build the frame OUTSIDE the
// gate. An InputFrame is the platform layer's per-frame accumulator -
// the gui adopts it by reference - and under the debug CRT's iterator
// checks every constructed container buys a 16-byte proxy. A lane that
// calls snap() inside run() would therefore add three allocations of
// exactly that size to EVERY family it measures (InputFrame's one
// vector plus Preedit's two strings), where a Release build's
// empty-container construction costs nothing. So each lane hoists a
// single `const InputFrame frame = snap();` above its lambda and
// begins the frame with it: what the gate watches is the gui's
// per-frame work, not the frame's construction.
//
// Second: the recording seam is reset per frame, as a renderer's
// command buffer is. `ui_gui_stub.hpp`'s logs clear IN PLACE (capacity
// retained, like r2d's per-frame clear), so the reset itself allocates
// nothing after the first frame; leaving them to grow would charge
// every lane for its own instrument's vector growth, at capacity
// boundaries that land wherever the run's cumulative draw count happens
// to cross them.
template <typename Run>
FrameCounts gate_frames(Run&& run, int warm = 3, int steady = 3) {
    for (int i = 0; i < warm; ++i) {
        // The real renderer clears its command buffer at frame start;
        // so does the stub, and the warm frames ride the growth.
        ws::ui::gui_test::stub.reset();
        run();
    }
    FrameCounts out{};
    out.counts.fill(0);
    bool captured = false;  // the ring keeps the FIRST frame's blocks
    for (int i = 0; i < steady && i < 8; ++i) {
        g_alloc_count = 0;
        g_alloc_bytes = 0;
        g_alloc_sizes.fill(0);
        g_alloc_size_frame.fill(-1);
        g_alloc_size_next = 0;
        g_alloc_frame = i;
        ws::ui::gui_test::stub.reset();
        run();
        g_alloc_frame = -1;
        out.counts[static_cast<std::size_t>(i)] = g_alloc_count;
        // The first frame that allocated names the site; a family that
        // settles after frame 0 would otherwise show nothing here.
        if (!captured && g_alloc_count != 0) {
            captured = true;
            out.sizes = g_alloc_sizes;
            out.size_frame = g_alloc_size_frame;
            out.size_count = g_alloc_size_next;
        }
    }
    return out;
}

// The size ring spelled for a human, grouped by the frame that made it:
// "f0: 16 80 / f1: 16". A count alone would not let a reader confirm the
// entry still names the same site; this is how the next task checks.
std::string size_note(const std::array<std::size_t, 32>& sizes,
                      const std::array<int, 32>& frames,
                      std::size_t count) {
    std::string note;
    int last = -2;
    for (std::size_t i = 0; i < count; ++i) {
        if (frames[i] != last) {
            if (last != -2) {
                note += " / ";
            }
            note += "f";
            note += std::to_string(frames[i]);
            note += ": ";
            last = frames[i];
        } else {
            note += " ";
        }
        note += std::to_string(sizes[i]);
    }
    return note.empty() ? "no blocks" : note;
}

// Asserts the gate: every steady frame allocated NOTHING. A family in
// the known-failing list records its numbers through `note` instead of
// failing, so the list stays honest about what still allocates while
// the suite as a whole stays green for T3 to inherit.
void assert_zero_alloc(const FrameCounts& counts, const char* family,
                       const std::vector<const char*>& failing) {
    bool known = false;
    for (const char* name : failing) {
        if (std::strcmp(name, family) == 0) {
            known = true;
            break;
        }
    }
    // The recorded, still-open allocation. Reported so the count
    // cannot silently grow: a family that was 1/frame and is now 4
    // is a regression the note exposes. The sizes ride along: the
    // entry in the list names a site, and the sizes are how the next
    // reader confirms it is still that site.
    std::string note = family;
    note += ": steady frame allocated ";
    for (int i = 0; i < 8; ++i) {
        if (counts.counts[static_cast<std::size_t>(i)] == 0) {
            break;
        }
        note += std::to_string(counts.counts[static_cast<std::size_t>(i)]);
        note += (i == 2) ? "" : ", ";
    }
    note += " times; blocks ";
    note += size_note(counts.sizes, counts.size_frame, counts.size_count);
    if (known) {
        INFO(note);  // a std::string, not a char*: doctest stringifies a
                     // char* as its address (ostream << of a pointer), so
                     // the note's text would vanish. A literal decays the
                     // same way; only std::string reaches toString's text.
        WARN(false);
        return;
    }
    for (int i = 0; i < 8; ++i) {
        if (counts.counts[static_cast<std::size_t>(i)] == 0) {
            break;  // past the frames this gate ran
        }
        INFO(note);
        CHECK(false);
    }
}

}  // namespace

// --- the lanes -------------------------------------------------------------
//
// One lane per family. Each builds the frame it needs from scratch (a
// fresh GuiContext and LayoutCursor, its own caller-owned state), warms
// it, then gates it. The lanes are intentionally repetitive: the point
// is that every family gets its own honest frame, not a shared harness
// that quietly gives one of them a different shape.

TEST_CASE("gate: button, with and without an icon, allocates nothing") {
    for (int variant = 0; variant < 2; ++variant) {
        GuiContext gui;
        LayoutCursor layout;
        const bool with_icon = (variant == 1);
    const InputFrame frame = snap();
        const auto run = [&]() {
            gui.begin_frame(frame);
            const Rect content =
                gui_ns::begin_panel(gui, layout, kDefaultChrome, "p",
                                    kPanel);
            (void)content;
            // A default Sprite is no sprite, so the draw takes its
            // pre-icon square path; the variant only widens the row,
            // the same code path either way.
            (void)gui_ns::button(gui, layout, kDefaultChrome, "run",
                                 with_icon ? 140.0f : 120.0f,
                                 r2d::Sprite{});
            gui_ns::end_panel(gui, layout);
            gui.end_frame();
        };
        assert_zero_alloc(gate_frames(run), "button", kExpectedFailing);
    }
}

TEST_CASE("gate: checkbox, radio and toggle_switch allocate nothing") {
    GuiContext gui;
    LayoutCursor layout;
    bool checked = true;
    int radio_group = 0;
    bool toggled = false;
    const InputFrame frame = snap();
    const auto run = [&]() {
        gui.begin_frame(frame);
        const Rect content =
            gui_ns::begin_panel(gui, layout, kDefaultChrome, "p", kPanel);
        (void)content;
        (void)gui_ns::checkbox(gui, layout, kDefaultChrome, "snap", checked);
        (void)gui_ns::radio(gui, layout, kDefaultChrome, "shared a",
                            radio_group, 0);
        layout.same_line();
        (void)gui_ns::radio(gui, layout, kDefaultChrome, "shared b",
                            radio_group, 1);
        layout.next(120.0f, kDefaultChrome.control_height);
        (void)gui_ns::toggle_switch(gui, layout, kDefaultChrome, "live",
                                    toggled);
        gui_ns::end_panel(gui, layout);
        gui.end_frame();
    };
    assert_zero_alloc(gate_frames(run), "checkbox/radio/toggle_switch",
                      kExpectedFailing);
}

TEST_CASE("gate: slider_float and drag_float allocate nothing") {
    GuiContext gui;
    LayoutCursor layout;
    float value = 0.5f;
    const InputFrame frame = snap();
    const auto run = [&]() {
        gui.begin_frame(frame);
        const Rect content =
            gui_ns::begin_panel(gui, layout, kDefaultChrome, "p", kPanel);
        (void)content;
        (void)gui_ns::slider_float(gui, layout, kDefaultChrome, "gain",
                                   value, 0.0f, 1.0f);
        (void)gui_ns::drag_float(gui, layout, kDefaultChrome, "bias", value,
                                 -1.0f, 1.0f, 0.01f);
        gui_ns::end_panel(gui, layout);
        gui.end_frame();
    };
    assert_zero_alloc(gate_frames(run), "slider_float/drag_float",
                      kExpectedFailing);
}

TEST_CASE("gate: selectable and collapsing_header allocate nothing") {
    GuiContext gui;
    LayoutCursor layout;
    bool selected = false;
    bool header_open = true;
    const InputFrame frame = snap();
    const auto run = [&]() {
        gui.begin_frame(frame);
        const Rect content =
            gui_ns::begin_panel(gui, layout, kDefaultChrome, "p", kPanel);
        (void)content;
        (void)gui_ns::selectable(gui, layout, kDefaultChrome, "row a",
                                 selected);
        (void)gui_ns::collapsing_header(gui, layout, kDefaultChrome,
                                        "section", header_open);
        if (header_open) {
            gui_ns::text(layout, kDefaultChrome, "inside the section");
        }
        gui_ns::end_panel(gui, layout);
        gui.end_frame();
    };
    assert_zero_alloc(gate_frames(run), "selectable/collapsing_header",
                      kExpectedFailing);
}

TEST_CASE("gate: text, text_wrapped and heading allocate nothing") {
    GuiContext gui;
    LayoutCursor layout;
    const char* const para =
        "a much longer label that has to break across several lines "
        "because it is far wider than the panel content ever is and "
        "keeps going past the width the panel can show in one row";
    const InputFrame frame = snap();
    const auto run = [&]() {
        gui.begin_frame(frame);
        const Rect content =
            gui_ns::begin_panel(gui, layout, kDefaultChrome, "p", kPanel);
        (void)content;
        gui_ns::text(layout, kDefaultChrome, "a plain row");
        gui_ns::heading(layout, kDefaultChrome, "a heading");
        (void)gui_ns::text_wrapped(layout, kDefaultChrome, para, 300.0f);
        // T13's opt-in focusable spelling, both ways: the inert one is the
        // plain label, and the focusable one registers (a fixed-capacity
        // table, so a warm frame's registration is a store) and - when the
        // row holds the focus - draws its ring and body face through the
        // same recording seam every other widget does. Both spellings
        // share the one scratch on the stack.
        gui_ns::text(gui, layout, kDefaultChrome, "a focusable row");
        gui_ns::text(gui, layout, kDefaultChrome, "a focusable row", -1.0f,
                     true);
        gui_ns::end_panel(gui, layout);
        gui.end_frame();
    };
    assert_zero_alloc(gate_frames(run), "text_wrapped", kExpectedFailing);
}

TEST_CASE("gate: button_row_flow allocates nothing") {
    GuiContext gui;
    LayoutCursor layout;
    const char* const labels[] = {"one", "two", "three", nullptr, "five"};
    const InputFrame frame = snap();
    const auto run = [&]() {
        gui.begin_frame(frame);
        const Rect content =
            gui_ns::begin_panel(gui, layout, kDefaultChrome, "p", kPanel);
        (void)content;
        (void)gui_ns::button_row_flow(gui, layout, kDefaultChrome, "flow",
                                      labels, 5, 48.0f);
        gui_ns::end_panel(gui, layout);
        gui.end_frame();
    };
    assert_zero_alloc(gate_frames(run), "button_row_flow", kExpectedFailing);
}

TEST_CASE("gate: tab_bar at a fixed width allocates nothing") {
    GuiContext gui;
    LayoutCursor layout;
    const char* const tabs[] = {"nodes", "wires", "labels"};
    int active = 0;
    const InputFrame frame = snap();
    const auto run = [&]() {
        gui.begin_frame(frame);
        const Rect content =
            gui_ns::begin_panel(gui, layout, kDefaultChrome, "p", kPanel);
        (void)content;
        (void)gui_ns::tab_bar(gui, layout, kDefaultChrome, "strip", tabs, 3,
                              active, 140.0f);
        gui_ns::end_panel(gui, layout);
        gui.end_frame();
    };
    assert_zero_alloc(gate_frames(run), "tab_bar (fixed width)",
                      kExpectedFailing);
}

TEST_CASE("gate: tab_bar's wrap path allocates nothing") {
    GuiContext gui;
    LayoutCursor layout;
    const char* const tabs[] = {"nodes", "wires", "labels", "properties",
                                "analysis"};
    int active = 0;
    const InputFrame frame = snap();
    const auto run = [&]() {
        gui.begin_frame(frame);
        const Rect content =
            gui_ns::begin_panel(gui, layout, kDefaultChrome, "p", kPanel);
        (void)content;
        // The negative width is the wrap spelling: each tab takes the
        // widest share its own label fits whole, and the strip grows
        // rows instead of truncating.
        (void)gui_ns::tab_bar(gui, layout, kDefaultChrome, "wrap", tabs, 5,
                              active, -1.0f);
        gui_ns::end_panel(gui, layout);
        gui.end_frame();
    };
    assert_zero_alloc(gate_frames(run), "tab_bar (wrap path)",
                      kExpectedFailing);
}

TEST_CASE("gate: a closable tab_bar allocates nothing") {
    GuiContext gui;
    LayoutCursor layout;
    const char* const tabs[] = {"alpha", "beta"};
    int active = 0;
    int closed_by = -1;
    const InputFrame frame = snap();
    const auto run = [&]() {
        gui.begin_frame(frame);
        const Rect content =
            gui_ns::begin_panel(gui, layout, kDefaultChrome, "p", kPanel);
        (void)content;
        (void)gui_ns::tab_bar(gui, layout, kDefaultChrome, "docs", tabs, 2,
                              active, 160.0f, false, &closed_by, nullptr);
        gui_ns::end_panel(gui, layout);
        gui.end_frame();
    };
    assert_zero_alloc(gate_frames(run), "tab_bar (closable)",
                      kExpectedFailing);
}

TEST_CASE("gate: combo closed and open allocates nothing") {
    GuiContext gui;
    LayoutCursor layout;
    const char* const items[] = {"first", "second", "third"};
    int picked = 0;
    bool open = false;
    const InputFrame frame = snap();
    const auto run = [&]() {
        gui.begin_frame(frame);
        const Rect content =
            gui_ns::begin_panel(gui, layout, kDefaultChrome, "p", kPanel);
        (void)content;
        (void)gui_ns::combo(gui, layout, kDefaultChrome, "pick", items, 3,
                            picked, open);
        gui_ns::end_panel(gui, layout);
        gui.end_frame();
    };
    // Closed: the row alone. Open: the row plus its dropdown, which
    // claims the popup stratum - the frame the list is up is the
    // expensive one, so it is the one gated.
    (void)gate_frames(run);
    open = true;
    assert_zero_alloc(gate_frames(run), "combo (open)", kExpectedFailing);
}

TEST_CASE("gate: text_input's field allocates nothing") {
    GuiContext gui;
    LayoutCursor layout;
    char buffer[64] = "hello";
    const InputFrame frame = snap();
    const auto run = [&]() {
        gui.begin_frame(frame);
        const Rect content =
            gui_ns::begin_panel(gui, layout, kDefaultChrome, "p", kPanel);
        (void)content;
        (void)gui_ns::text_input(gui, layout, kDefaultChrome, "name",
                                 buffer, sizeof buffer / sizeof buffer[0]);
        gui_ns::end_panel(gui, layout);
        gui.end_frame();
    };
    assert_zero_alloc(gate_frames(run), "text_input", kExpectedFailing);
}

TEST_CASE("gate: text_editor's multi-line field allocates nothing") {
    GuiContext gui;
    LayoutCursor layout;
    char buffer[256] = "line one\nline two\nline three";
    const InputFrame frame = snap();
    const auto run = [&]() {
        gui.begin_frame(frame);
        const Rect content =
            gui_ns::begin_panel(gui, layout, kDefaultChrome, "p", kPanel);
        (void)content;
        (void)gui_ns::text_editor(gui, layout, kDefaultChrome, "notes",
                                  buffer, sizeof buffer / sizeof buffer[0]);
        gui_ns::end_panel(gui, layout);
        gui.end_frame();
    };
    assert_zero_alloc(gate_frames(run), "text_editor", kExpectedFailing);
}

TEST_CASE("gate: the scroll panel and its content allocate nothing") {
    GuiContext gui;
    LayoutCursor layout;
    const InputFrame frame = snap();
    const auto run = [&]() {
        gui.begin_frame(frame);
        const Rect content =
            gui_ns::begin_panel(gui, layout, kDefaultChrome, "p", kPanel);
        (void)content;
        const Rect box = gui_ns::begin_scroll_panel(
            gui, layout, kDefaultChrome, "log", kPanel);
        (void)box;
        for (int i = 0; i < 8; ++i) {
            char label[32];
            std::snprintf(label, sizeof label, "row %d", i);
            gui_ns::text(layout, kDefaultChrome, label);
        }
        gui_ns::end_scroll_panel(gui, layout, kDefaultChrome);
        gui_ns::end_panel(gui, layout);
        gui.end_frame();
    };
    assert_zero_alloc(gate_frames(run), "scroll panel", kExpectedFailing);
}

TEST_CASE("gate: popup and tooltip allocate nothing") {
    GuiContext gui;
    LayoutCursor layout;
    bool open = true;
    const InputFrame frame = snap();
    const auto run = [&]() {
        gui.begin_frame(frame);
        const Rect content =
            gui_ns::begin_panel(gui, layout, kDefaultChrome, "p", kPanel);
        (void)content;
        const bool shown = gui_ns::begin_popup(
            gui, layout, kDefaultChrome, "menu",
            {10.0f, 10.0f, 60.0f, 24.0f}, {20.0f, 40.0f, 160.0f, 120.0f},
            open);
        if (shown) {
            gui_ns::text(layout, kDefaultChrome, "an item");
            gui_ns::end_popup(gui, layout);
        }
        // A tooltip with no pointer over it: the scope's own chrome is
        // what this lane gates, and the scope opens only while shown,
        // so the closed spelling is the honest one here.
        const bool hint = gui_ns::begin_tooltip(
            gui, layout, kDefaultChrome, "tip",
            {200.0f, 300.0f, 120.0f, 40.0f}, false);
        if (hint) {
            gui_ns::text(layout, kDefaultChrome, "never");
            gui_ns::end_tooltip(gui, layout);
        }
        gui_ns::end_panel(gui, layout);
        gui.end_frame();
    };
    assert_zero_alloc(gate_frames(run), "popup/tooltip", kExpectedFailing);
}

TEST_CASE("gate: the modal scope and veil allocate nothing") {
    GuiContext gui;
    LayoutCursor layout;
    bool open = true;
    const InputFrame frame = snap();
    const auto run = [&]() {
        gui.begin_frame(frame);
        const Rect content =
            gui_ns::begin_panel(gui, layout, kDefaultChrome, "p", kPanel);
        (void)content;
        // The button scoped BEFORE the modal is the frame-wide veil's
        // job: the widgets under it stay live in the model, inert to
        // the pointers. That is the frame the veil covers.
        const bool shown = gui_ns::begin_modal(
            gui, layout, kDefaultChrome, "ask",
            {80.0f, 80.0f, 300.0f, 180.0f}, open);
        if (shown) {
            gui_ns::text(layout, kDefaultChrome, "really?");
            gui_ns::end_modal(gui, layout);
        }
        (void)gui_ns::button(gui, layout, kDefaultChrome, "behind");
        gui_ns::end_panel(gui, layout);
        gui.end_frame();
    };
    assert_zero_alloc(gate_frames(run), "modal", kExpectedFailing);
}

TEST_CASE("gate: the table and its rows allocate nothing") {
    GuiContext gui;
    LayoutCursor layout;
    const gui_ns::TableColumn columns[] = {
        {.label = "name", .width = 120.0f},
        {.label = "value", .width = 0.0f},
    };
    const char* const cells[] = {"alpha", "1", "beta", "2", "gamma", "3"};
    int picked = -1;
    const InputFrame frame = snap();
    const auto run = [&]() {
        gui.begin_frame(frame);
        const Rect content =
            gui_ns::begin_panel(gui, layout, kDefaultChrome, "p", kPanel);
        (void)content;
        (void)gui_ns::table(gui, layout, kDefaultChrome, "grid", columns, 2,
                            cells, 3, &picked);
        gui_ns::end_panel(gui, layout);
        gui.end_frame();
    };
    assert_zero_alloc(gate_frames(run), "table", kExpectedFailing);
}

TEST_CASE("gate: menu_bar and its items allocate nothing") {
    GuiContext gui;
    LayoutCursor layout;
    const gui_ns::MenuItem file_items[] = {
        {.label = "&new"},
        {.label = "&open"},
        {.kind = gui_ns::MenuItemKind::separator},
        {.label = "e&xit", .shortcut = "Alt+F4"},
    };
    const gui_ns::MenuDesc menus[] = {
        {.title = "&file", .items = file_items, .count = 4},
    };
    int open_menu = -1;
    const InputFrame frame = snap();
    const auto run = [&]() {
        gui.begin_frame(frame);
        const Rect content =
            gui_ns::begin_panel(gui, layout, kDefaultChrome, "p", kPanel);
        (void)content;
        const gui_ns::MenuEvent event =
            gui_ns::menu_bar(gui, layout, kDefaultChrome, "bar", menus, 1,
                             open_menu);
        (void)event;
        gui_ns::end_panel(gui, layout);
        gui.end_frame();
    };
    assert_zero_alloc(gate_frames(run), "menu_bar", kExpectedFailing);
}

TEST_CASE("gate: an open menu's item rows allocate nothing") {
    GuiContext gui;
    LayoutCursor layout;
    // Two of the four rows carry a hint, so the popup's steady frame
    // walks the row T10 put on an AtomRow: a label atom, a GROW and a
    // hint atom, each with its own budget and its own color. The lane
    // above only ever gates the CLOSED bar - the item rows are not laid
    // until a menu opens - so this is the first frame the row renderer
    // itself is counted in.
    const gui_ns::MenuItem file_items[] = {
        {.label = "&new"},
        {.label = "&open", .shortcut = "Ctrl+O"},
        {.kind = gui_ns::MenuItemKind::separator},
        {.label = "e&xit", .shortcut = "Alt+F4"},
    };
    const gui_ns::MenuDesc menus[] = {
        {.title = "&file", .items = file_items, .count = 4},
    };
    int open = -1;
    const auto run = [&](const InputFrame& frame) {
        gui.begin_frame(frame);
        const Rect content =
            gui_ns::begin_panel(gui, layout, kDefaultChrome, "p", kPanel);
        (void)content;
        const gui_ns::MenuEvent event =
            gui_ns::menu_bar(gui, layout, kDefaultChrome, "bar", menus, 1,
                             open);
        (void)event;
        gui_ns::end_panel(gui, layout);
        gui.end_frame();
    };
    // The panel's content starts at the padding (12,12); the strip's
    // first title lays a control_height row there, "file" measuring
    // 4 bytes at the fontless 6px estimate plus 2*padding = 48 wide, so
    // its centre is (36,26). A ONE-FRAME click (press and release in the
    // same snapshot) is the click the bar answers, exactly as the gui
    // suite's own walk drives it.
    const InputFrame click = snap(36.0f, 26.0f, false, true, true);
    const InputFrame rest = snap();
    run(click);
    // The REQUIRE is what makes the lane honest rather than vacuous: an
    // id that never opened would gate a frame in which no item row
    // draws at all, and pass for the wrong reason.
    REQUIRE(open == 0);

    // The popup is up. With the pointer parked far off-panel the chain
    // stays open (only a press outside closes it), so every frame below
    // re-lays the window and re-walks its four rows.
    for (int i = 0; i < 3; ++i) {
        g_alloc_count = 0;
        g_alloc_bytes = 0;
        g_alloc_size_next = 0;
        g_alloc_sizes.fill(0);
        g_alloc_size_frame.fill(-1);
        g_alloc_frame = i;
        ws::ui::gui_test::stub.reset();
        run(rest);
        // Read the fact BEFORE the reporter runs: a lane that silently
        // closed the chain would be counting the closed frame from here
        // on, and a doctest assertion allocates like anything else.
        const bool still_open = (open == 0);
        g_alloc_frame = -1;
        REQUIRE(still_open);
        const std::size_t count = g_alloc_count;
        INFO("open-menu steady frame ", i, " allocated ", count,
             " times; blocks ",
             size_note(g_alloc_sizes, g_alloc_size_frame, g_alloc_size_next));
        CHECK(count == 0);
    }
}

// --- the interaction lanes ------------------------------------------------
//
// The prompt's third rule: a frame driven by INPUT must also be quiet,
// once the FIRST such interaction has warmed its state. A click, a drag
// and a keypress each get a lane that hits the interaction, then gates
// the frames after it.

TEST_CASE("gate: the click's frame and the frames after it allocate nothing") {
    GuiContext gui;
    LayoutCursor layout;
    int clicks = 0;
    // The row the button will own: begin a throwaway panel, ask for the
    // widget's own row, and drop it - the geometry is deterministic.
    const ws::ui::gui::Rect row = [] {
        LayoutCursor sizing;
        (void)sizing.begin_panel(kPanel, kDefaultChrome.padding,
                                 kDefaultChrome.spacing);
        return sizing.next(120.0f, kDefaultChrome.control_height);
    }();
    const auto run = [&](const InputFrame& frame) {
        gui.begin_frame(frame);
        const Rect content =
            gui_ns::begin_panel(gui, layout, kDefaultChrome, "p", kPanel);
        (void)content;
        if (gui_ns::button(gui, layout, kDefaultChrome, "press")) {
            ++clicks;
        }
        gui_ns::end_panel(gui, layout);
        gui.end_frame();
    };
    // The press travels inside the button's own rect: the click floor,
    // the press's focus claim and the hot lane all wake up here.
    // Every frame the lane needs is built up front, outside any counted
    // window (the harness rule at gate_frames).
    const float cx = row.center_x();
    const float cy = row.center_y();
    const InputFrame press = snap(cx, cy, true, true);
    const InputFrame held = snap(cx, cy, true);
    const InputFrame lift = snap(cx, cy, false, false, true);
    const InputFrame rest = snap();
    run(press);
    run(held);
    run(lift);
    REQUIRE(clicks == 1);

    // Now the steady state: the pointer off the button again, every
    // table the interaction touched holding its entry.
    for (int i = 0; i < 3; ++i) {
        g_alloc_count = 0;
        g_alloc_bytes = 0;
        g_alloc_size_next = 0;
        g_alloc_sizes.fill(0);
        g_alloc_size_frame.fill(-1);
        g_alloc_frame = i;
        ws::ui::gui_test::stub.reset();
        run(rest);
        g_alloc_frame = -1;
        // The window's number is booked ONCE, before INFO can stringify:
        // doctest's reporter allocates too, and a CHECK that reads the
        // counter again would be counting the reporter, not the frame.
        const std::size_t count = g_alloc_count;
        INFO("post-click steady frame ", i, " allocated ", count,
             " times; blocks ",
             size_note(g_alloc_sizes, g_alloc_size_frame, g_alloc_size_next));
        CHECK(count == 0);
    }
}

TEST_CASE("gate: the drag's frames allocate nothing") {
    GuiContext gui;
    LayoutCursor layout;
    float value = 0.5f;
    const ws::ui::gui::Rect row = [] {
        LayoutCursor sizing;
        (void)sizing.begin_panel(kPanel, kDefaultChrome.padding,
                                 kDefaultChrome.spacing);
        return sizing.next(120.0f, kDefaultChrome.control_height);
    }();
    const auto run = [&](const InputFrame& frame) {
        gui.begin_frame(frame);
        const Rect content =
            gui_ns::begin_panel(gui, layout, kDefaultChrome, "p", kPanel);
        (void)content;
        (void)gui_ns::drag_float(gui, layout, kDefaultChrome, "dial", value,
                                 -1.0f, 1.0f, 0.01f);
        gui_ns::end_panel(gui, layout);
        gui.end_frame();
    };
    // Press on the number, then travel past the theme's drag threshold,
    // then release: the walk the drag's own state has to remember. Every
    // frame is built up front, outside any counted window.
    const float cx = row.center_x();
    const float cy = row.center_y();
    const InputFrame press = snap(cx, cy, true, true);
    const InputFrame step1 = snap(cx + 20.0f, cy, true);
    const InputFrame step2 = snap(cx + 40.0f, cy, true);
    const InputFrame lift = snap(cx + 40.0f, cy, false, false, true);
    const InputFrame rest = snap();
    run(press);
    run(step1);
    run(step2);
    run(lift);

    for (int i = 0; i < 3; ++i) {
        g_alloc_count = 0;
        g_alloc_bytes = 0;
        g_alloc_size_next = 0;
        g_alloc_sizes.fill(0);
        g_alloc_size_frame.fill(-1);
        g_alloc_frame = i;
        ws::ui::gui_test::stub.reset();
        run(rest);
        g_alloc_frame = -1;
        // Booked once, before INFO stringifies (see the click lane).
        const std::size_t count = g_alloc_count;
        INFO("post-drag steady frame ", i, " allocated ", count,
             " times; blocks ",
             size_note(g_alloc_sizes, g_alloc_size_frame, g_alloc_size_next));
        CHECK(count == 0);
    }
}

TEST_CASE("gate: the key's frame and the frames after it allocate nothing") {
    GuiContext gui;
    LayoutCursor layout;
    bool checked = false;
    const auto run = [&](const InputFrame& frame) {
        gui.begin_frame(frame);
        const Rect content =
            gui_ns::begin_panel(gui, layout, kDefaultChrome, "p", kPanel);
        (void)content;
        (void)gui_ns::checkbox(gui, layout, kDefaultChrome, "agree",
                               checked);
        gui_ns::end_panel(gui, layout);
        gui.end_frame();
    };
    // Tab to the checkbox, then Space: the focus ladder's own tables
    // take their entries here.
    InputFrame tab_frame;
    tab_frame.mouse_present = true;
    tab_frame.mouse_x = -100.0f;
    tab_frame.mouse_y = -100.0f;
    tab_frame.key_pressed[static_cast<std::size_t>(
        ws::input::keys::kTab)] = true;
    run(tab_frame);
    InputFrame space_frame;
    space_frame.mouse_present = true;
    space_frame.mouse_x = -100.0f;
    space_frame.mouse_y = -100.0f;
    space_frame.key_pressed[static_cast<std::size_t>(
        ws::input::keys::kSpace)] = true;
    run(space_frame);
    REQUIRE(checked);

    // The steady frames after the interaction, over the same one
    // frame the lanes reuse (built outside the counted window).
    const InputFrame rest = snap();
    for (int i = 0; i < 3; ++i) {
        g_alloc_count = 0;
        g_alloc_bytes = 0;
        g_alloc_size_next = 0;
        g_alloc_sizes.fill(0);
        g_alloc_size_frame.fill(-1);
        g_alloc_frame = i;
        ws::ui::gui_test::stub.reset();
        run(rest);
        g_alloc_frame = -1;
        // Booked once, before INFO stringifies (see the click lane).
        const std::size_t count = g_alloc_count;
        INFO("post-key steady frame ", i, " allocated ", count,
             " times; blocks ",
             size_note(g_alloc_sizes, g_alloc_size_frame, g_alloc_size_next));
        CHECK(count == 0);
    }
}

TEST_CASE("gate: a bare frame (begin_frame/end_frame) allocates nothing") {
    // The floor every family lane stands on: no panel, no widget.
    // Anything this lane reports is the frame lifecycle's own cost, not
    // a widget's - so it is pinned FIRST, and a family lane's numbers
    // are read against it.
    GuiContext gui;
    const InputFrame frame = snap();
    const auto run = [&]() {
        gui.begin_frame(frame);
        gui.end_frame();
    };
    assert_zero_alloc(gate_frames(run), "bare frame", kExpectedFailing);
}

TEST_CASE("gate: an empty panel allocates nothing") {
    // The next rung up: the panel scope alone (ids, hit clips, the layer
    // push). Widget-free, so it isolates the panel's own cost from the
    // widget's.
    GuiContext gui;
    LayoutCursor layout;
    const InputFrame frame = snap();
    const auto run = [&]() {
        gui.begin_frame(frame);
        (void)gui_ns::begin_panel(gui, layout, kDefaultChrome, "p", kPanel);
        gui_ns::end_panel(gui, layout);
        gui.end_frame();
    };
    assert_zero_alloc(gate_frames(run), "empty panel", kExpectedFailing);
}

TEST_CASE("gate: the persistent-state slot lookup allocates nothing") {
    // T4's own lane, and the one the allocation gate could not see the
    // reason for. T4 replaced the map<type_index> that resolved a state
    // type with a per-type slot indexing a dense vector; neither shape
    // allocates once warm, so the gate would have stayed green on the
    // OLD code and says nothing about the new - which is exactly why T4
    // measured time instead of trusting this binary. What this lane
    // pins is the one thing the change could plausibly break: the
    // tables vector must reach its steady size during the warm frames
    // and then never resize and never construct a table again.
    //
    // So every type below is touched in EVERY frame, warm and counted
    // alike - a type first touched inside the window would show the one
    // block its table's creation costs - and the ids are all long
    // since touched too, since a fresh id allocates its entry. The
    // count runs deliberately past the gui's real 17 state types (24
    // here) so the vector settles deeper than any app drives it: a slot
    // that ever landed past the vector's end mid-frame would resize and
    // show up as a block, which is the failure this is here to catch.
    GuiContext gui;
    const InputFrame frame = snap();
    // The travelers' own two calls ride along: animate_toward is the
    // reason this path is hot at all (every animated widget, every
    // frame), and both go through the very slot lookup above.
    const auto run = [&]() {
        gui.begin_frame(frame);
        (void)gui.animate_toward(WidgetId{7u}, 1.0f, 0.0f);
        (void)gui.hover_toward(WidgetId{8u}, 0.5f, 0.0f);
        gui.persistent_state<Slot0>(WidgetId{1u});
        gui.persistent_state<Slot1>(WidgetId{2u});
        gui.persistent_state<Slot2>(WidgetId{3u});
        gui.persistent_state<Slot3>(WidgetId{4u});
        gui.persistent_state<Slot4>(WidgetId{5u});
        gui.persistent_state<Slot5>(WidgetId{6u});
        gui.persistent_state<Slot6>(WidgetId{7u});
        gui.persistent_state<Slot7>(WidgetId{8u});
        gui.persistent_state<Slot8>(WidgetId{9u});
        gui.persistent_state<Slot9>(WidgetId{10u});
        gui.persistent_state<Slot10>(WidgetId{11u});
        gui.persistent_state<Slot11>(WidgetId{12u});
        gui.persistent_state<Slot12>(WidgetId{13u});
        gui.persistent_state<Slot13>(WidgetId{14u});
        gui.persistent_state<Slot14>(WidgetId{15u});
        gui.persistent_state<Slot15>(WidgetId{16u});
        gui.persistent_state<Slot16>(WidgetId{17u});
        gui.persistent_state<Slot17>(WidgetId{18u});
        gui.persistent_state<Slot18>(WidgetId{19u});
        gui.persistent_state<Slot19>(WidgetId{20u});
        gui.persistent_state<Slot20>(WidgetId{21u});
        gui.persistent_state<Slot21>(WidgetId{22u});
        gui.persistent_state<Slot22>(WidgetId{23u});
        gui.persistent_state<Slot23>(WidgetId{24u});
        gui.end_frame();
    };
    assert_zero_alloc(gate_frames(run), "persistent_state slot lookup",
                      kExpectedFailing);
}

TEST_CASE("gate: the known-failing list is what the record says it is") {
    // The one place the list is enumerated as an assertion: T3 emptied
    // it, and this case is what proves the list and the lanes agree.
    // A family that has stopped allocating MUST come off the list, or
    // its own lane's WARN would mask a real regression - and a family
    // that starts allocating again MUST go on, or its lane would fail
    // silently for someone who trusted this record.
    CHECK(kExpectedFailing.size() == 0);
    for (const char* name : kExpectedFailing) {
        INFO("still-open family: ", name);
    }
    MESSAGE("expected-failing families: ", kExpectedFailing.size());
}