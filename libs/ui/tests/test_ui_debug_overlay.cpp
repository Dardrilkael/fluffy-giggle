// The T8 debug overlay suite. Two halves, and they are tested
// differently on purpose:
//
//   1. THE RING (the recording half) is driven through real GuiContext
//      frames - begin_frame, widget calls through hit_test, end_frame -
//      because the ring's whole claim is that it records what the
//      hit-testing ACTUALLY did. A test that pushed ring entries by
//      hand would be testing the table, not the recording, and the
//      recording is the part that can lie.
//
//   2. THE DRAW (draw_debug_overlay) is asserted through the recording
//      r2d stub: the overlay's contract is "an edge per recorded rect,
//      at the right layer, and nothing when it has nothing to draw", and
//      the stub is the one seam that can see a draw call from a headless
//      test.
//
// The third thing this suite pins down is the COST CONTRACT the whole
// task rests on: recording is off by default, the ring stays null while
// it is off, and the per-frame clear is a null check. Those are
// asserted as observable state rather than assumed.

#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <ws/ui/gui/debug_overlay.hpp>
#include <ws/ui/gui/gui_context.hpp>
#include <ws/ui/gui/layout_cursor.hpp>
#include <ws/ui/gui/theme.hpp>
#include <ws/ui/gui/widgets.hpp>

#include "gui/gui.h"
#include "ui_gui_stub.hpp"

#include <ws/ui/renderer2d.hpp>

#include <cstdint>

namespace {

using ws::ui::gui::ChromeTheme;
using ws::ui::gui::DebugRingEntry;
using ws::ui::gui::DebugRingView;
using ws::ui::gui::GuiContext;
using ws::ui::gui::LayoutCursor;
using ws::ui::gui::Rect;
using ws::ui::gui::WidgetId;
using ws::ui::gui_test::stub;

// A pointer nowhere near any widget, so nothing claims and no hover
// builds: the ring records a resting frame.
ws::input::InputFrame resting() {
    ws::input::InputFrame frame;
    frame.mouse_x = -1000.0f;
    frame.mouse_y = -1000.0f;
    frame.mouse_present = true;
    return frame;
}

// The stock chrome: the overlay takes a theme only for the colours and
// metrics it borrows, so the theme a case uses is the stock one unless
// it says otherwise.
const ChromeTheme& theme_of() {
    return ws::ui::gui::kDefaultChrome;
}

// The first entry for an id, or nullptr.
const DebugRingEntry* find_id(const DebugRingView& view, WidgetId id) {
    for (const DebugRingEntry& e : view) {
        if (e.id == id) {
            return &e;
        }
    }
    return nullptr;
}

}  // namespace

// ============================================================================
// HALF 1 - the recording machinery
// ============================================================================

TEST_CASE("debug overlay: off by default, and off means owns nothing") {
    GuiContext gui;
    // The cost contract as observable state: the switch is false, the
    // window is empty with a null pointer (so the draw's early-out is
    // one null check), and a context that never turns recording on
    // allocates no ring at all.
    CHECK(!gui.debug_recording());
    const DebugRingView view = gui.debug_ring();
    CHECK(view.empty());
    CHECK(view.entries == nullptr);
    CHECK(view.count == 0);
}

TEST_CASE("debug overlay: a frame that never recorded empties the window") {
    GuiContext gui;
    gui.set_debug_recording(true);
    const ws::input::InputFrame input = resting();
    // begin_frame's clear runs before any hit_test: a frame that
    // hit-tested nothing must not publish last frame's picture, and the
    // null-capable window is what makes that observable.
    gui.begin_frame(input);
    gui.end_frame();
    const DebugRingView view = gui.debug_ring();
    CHECK(view.empty());
    CHECK(view.entries == nullptr);
    CHECK(view.count == 0);
}

TEST_CASE("debug overlay: one entry per hit_test, with the claimable rect") {
    GuiContext gui;
    gui.set_debug_recording(true);

    LayoutCursor layout;
    const ChromeTheme theme;
    const Rect panel{0.0f, 0.0f, 200.0f, 300.0f};
    (void)layout.begin_panel(panel, 0.0f);
    const Rect row = layout.next(80.0f, theme.control_height);

    gui.begin_frame(resting());
    const WidgetId id = gui.ids().id("Tap");
    const auto result = gui.state(id, row);
    CHECK(result.hit.hovered == false);  // the pointer is parked far away
    gui.end_frame();

    const DebugRingView view = gui.debug_ring();
    CHECK(view.count == 1);
    REQUIRE(view.entries != nullptr);
    const DebugRingEntry& e = view[0];
    CHECK(e.id == id);
    // The recorded rect is what the claims ran against - the padded
    // bounds intersected with the innermost hit clip. With no clip and
    // no padding in play that is the row the widget handed hit_test, so
    // the ring reports WHERE THE WIDGET IS, not where something else put
    // it.
    CHECK(e.rect.y == row.y);
    CHECK(e.rect.height == row.height);
    // A resting frame: nothing hot, nothing active, nothing focused.
    CHECK(!e.hot);
    CHECK(!e.active);
    CHECK(!e.focused);
    (void)layout.end_panel();
}

TEST_CASE("debug overlay: the pointer's frame lights the live hot claim") {
    GuiContext gui;
    gui.set_debug_recording(true);

    LayoutCursor layout;
    const ChromeTheme theme;
    const Rect panel{0.0f, 0.0f, 200.0f, 300.0f};
    (void)layout.begin_panel(panel, 0.0f);
    const Rect row = layout.next(80.0f, theme.control_height);
    (void)layout.end_panel();

    ws::input::InputFrame input;
    input.mouse_present = true;
    input.mouse_x = row.x + 10.0f;
    input.mouse_y = row.y + 10.0f;

    gui.begin_frame(input);
    const WidgetId id = gui.ids().id("Hover");
    const auto result = gui.state(id, row);
    // The LIVE claim, which is one frame ahead of the settled visual
    // the widget paints: the overlay is a developer's instrument, so it
    // shows what the pointer is over NOW rather than what will tint
    // next frame.
    CHECK(gui.is_hot(id));
    gui.end_frame();

    const DebugRingEntry* e = find_id(gui.debug_ring(), id);
    REQUIRE(e != nullptr);
    CHECK(e->hot);
    CHECK(!e->active);
    (void)result;
}

TEST_CASE("debug overlay: a held press records the active claim") {
    GuiContext gui;
    gui.set_debug_recording(true);

    LayoutCursor layout;
    const ChromeTheme theme;
    const Rect panel{0.0f, 0.0f, 200.0f, 300.0f};
    (void)layout.begin_panel(panel, 0.0f);
    const Rect row = layout.next(80.0f, theme.control_height);
    (void)layout.end_panel();

    ws::input::InputFrame press;
    press.mouse_present = true;
    press.mouse_x = row.x + 10.0f;
    press.mouse_y = row.y + 10.0f;
    press.mouse_down[0] = true;
    // The EDGE is what claims: a widget's press is a frame fact, not a
    // held-state one (a held button from an earlier frame is capture,
    // and a fresh claim is what this case is about).
    press.mouse_pressed[0] = true;

    gui.begin_frame(press);
    const WidgetId id = gui.ids().id("Drag");
    (void)gui.state(id, row);
    gui.end_frame();

    const DebugRingEntry* e = find_id(gui.debug_ring(), id);
    REQUIRE(e != nullptr);
    // active, and a fresh press is also a hot claim - the two are not
    // exclusive, and an overlay that showed one or the other would hide
    // a drag that started this very frame.
    CHECK(e->active);
    CHECK(e->hot);
}

TEST_CASE("debug overlay: focus is a keyboard fact, not a claim") {
    GuiContext gui;
    gui.set_debug_recording(true);

    LayoutCursor layout;
    const ChromeTheme theme;
    const Rect panel{0.0f, 0.0f, 200.0f, 300.0f};
    (void)layout.begin_panel(panel, 0.0f);
    const Rect row = layout.next(80.0f, theme.control_height);
    (void)layout.end_panel();

    const WidgetId id = gui.ids().id("Key");
    gui.begin_frame(resting());
    // The keyboard's resting hot, set the way a real widget takes it:
    // focus is a fact the frame settles on, carried ACROSS frames (the
    // press edge that latched it is long gone). Note the order - set
    // first, then hit-test - because the ring records what the frame
    // settled, and this is the state the overlay must show for it.
    gui.register_focusable(id);
    gui.set_focus(id);
    CHECK(gui.is_focused(id));
    (void)gui.state(id, row);
    gui.end_frame();

    const DebugRingEntry* e = find_id(gui.debug_ring(), id);
    REQUIRE(e != nullptr);
    CHECK(e->focused);
    // The pointer is parked nowhere, so a focused row is not a hot one:
    // two independent facts an overlay must be able to show apart.
    CHECK(!e->hot);
    CHECK(!e->active);
}

TEST_CASE("debug overlay: a clipped widget records the sliver it owns") {
    GuiContext gui;
    gui.set_debug_recording(true);

    // The whole point of recording the CLAIMABLE rect rather than the
    // widget's own: a row a scroll panel pushed past its viewport
    // hit-tests against the intersection, so the ring shows what the
    // pointer can actually reach - the sliver, not the row.
    // The clip is pushed INSIDE the frame, like the panels do:
    // begin_frame resets the hit-clip stack (an unclosed scope from an
    // early return never outlives its frame), so a clip pushed before
    // the frame would be gone by the time anything hit-tests.
    const Rect full{0.0f, 100.0f, 200.0f, 100.0f};
    const Rect clip{0.0f, 100.0f, 200.0f, 30.0f};  // 30px of the row visible
    const WidgetId id = gui.ids().id("row");
    gui.begin_frame(resting());
    gui.push_hit_clip(clip);
    (void)gui.state(id, full);
    gui.pop_hit_clip();
    gui.end_frame();

    const DebugRingEntry* e = find_id(gui.debug_ring(), id);
    REQUIRE(e != nullptr);
    // The sliver: same origin, the CLIP's height. A ring that recorded
    // the widget's own rect would answer "why is my row wrong" with a
    // picture of a row the pointer cannot touch.
    CHECK(e->rect.x == clip.x);
    CHECK(e->rect.y == clip.y);
    CHECK(e->rect.width == clip.width);
    CHECK(e->rect.height == 30.0f);
}

TEST_CASE("debug overlay: a fully clipped widget records nothing") {
    GuiContext gui;
    gui.set_debug_recording(true);

    // Scrolled entirely clear of the viewport: the intersection is
    // empty, so the widget claims nothing and the ring must not show a
    // box for it. This is the case that makes the overlay trustworthy
    // for "where did my pointer land" - an invisible row is invisible.
    const WidgetId id = gui.ids().id("gone");
    const Rect scrolled{0.0f, 400.0f, 200.0f, 24.0f};
    gui.begin_frame(resting());
    gui.push_hit_clip(Rect{0.0f, 0.0f, 200.0f, 50.0f});
    (void)gui.state(id, scrolled);
    gui.pop_hit_clip();
    gui.end_frame();

    // The row DID hit-test (it is a live widget, it just owns nothing), so
    // the entry exists - and its claimable rect has NO AREA.
    // intersect_rects is a plain max/min, not a clamp: a row scrolled
    // clear of the viewport interleaves to a rect whose height is
    // negative, which is the arithmetic "these two do not overlap" in a
    // form every caller already guards on (the claims test area, the draw
    // does). The ring therefore never shows a box for it.
    CHECK(!gui.debug_ring().empty());
    const DebugRingEntry* e = find_id(gui.debug_ring(), id);
    REQUIRE(e != nullptr);
    CHECK(e->rect.height <= 0.0f);
    // And the draw agrees: a rect with no area draws no edge at all,
    // which is the invariant that keeps an overlay honest - it can only
    // ever draw where the pointer could have gone.
    stub.reset();
    ws::ui::gui::draw_debug_overlay(gui, theme_of());
    CHECK(stub.lines == 0);
}

TEST_CASE("debug overlay: a widget inside a disabled scope never enters the ring") {
    GuiContext gui;
    gui.set_debug_recording(true);

    // The M10 rule, seen from the overlay's side: state() short-circuits
    // a locked scope before hit_test, so a disabled row is never
    // recorded and the overlay cannot draw it. Correct rather than
    // incomplete - the overlay shows what the pointer CAN reach, and a
    // locked row is not that (the widget still draws its own dim face).
    const ChromeTheme theme;
    const Rect row{0.0f, 0.0f, 80.0f, theme.control_height};
    const WidgetId id = gui.ids().id("locked");
    gui.begin_frame(resting());
    (void)gui.state(id, row, /*disabled=*/true);
    gui.end_frame();

    CHECK(gui.debug_ring().empty());
}

TEST_CASE("debug overlay: the per-frame clear is a null check when off") {
    GuiContext gui;
    // The frame lifecycle with recording off touches the ring once -
    // begin_frame's clear, which returns on the null pointer. The
    // observable proof that the whole layer costs nothing when off: the
    // window stays empty and null through a frame that ran widgets.
    LayoutCursor layout;
    const ChromeTheme theme;
    (void)layout.begin_panel(Rect{0.0f, 0.0f, 200.0f, 300.0f}, 0.0f);
    const Rect row = layout.next(80.0f, theme.control_height);
    (void)layout.end_panel();

    gui.begin_frame(resting());
    const WidgetId id = gui.ids().id("Free");
    (void)gui.state(id, row);
    gui.end_frame();

    CHECK(!gui.debug_recording());
    CHECK(gui.debug_ring().empty());
    CHECK(gui.debug_ring().entries == nullptr);
}

TEST_CASE("debug overlay: turning it back off frees the table") {
    GuiContext gui;
    gui.set_debug_recording(true);
    CHECK(gui.debug_recording());
    const Rect row{0.0f, 0.0f, 80.0f, 24.0f};
    gui.begin_frame(resting());
    const WidgetId id = gui.ids().id("Temporary");
    (void)gui.state(id, row);
    gui.end_frame();
    CHECK(gui.debug_ring().count == 1);  // it was recording

    gui.set_debug_recording(false);
    CHECK(!gui.debug_recording());
    // Freed, not just emptied: a context that recorded for a while and
    // stopped must not keep a 512-entry table alive for a view nobody
    // asks for - and this is the observable half of that promise.
    CHECK(gui.debug_ring().entries == nullptr);
    // And the frame's own recording stops with it: a widget that
    // hit-tests with the switch off records nothing even though it is
    // the same context that recorded a moment ago.
    gui.begin_frame(resting());
    (void)gui.state(id, row);
    gui.end_frame();
    CHECK(gui.debug_ring().entries == nullptr);
}

TEST_CASE("debug overlay: entries land in hit_test order") {
    GuiContext gui;
    gui.set_debug_recording(true);

    LayoutCursor layout;
    const ChromeTheme theme;
    (void)layout.begin_panel(Rect{0.0f, 0.0f, 200.0f, 300.0f}, 0.0f);
    const Rect row = layout.next(80.0f, theme.control_height);
    (void)layout.end_panel();

    gui.begin_frame(resting());
    const WidgetId first = gui.ids().id("one");
    const WidgetId second = gui.ids().id("two");
    (void)gui.state(first, row);
    (void)gui.state(second, Rect{row.x, row.y + row.height, row.width, row.height});
    gui.end_frame();

    const DebugRingView view = gui.debug_ring();
    CHECK(view.count == 2);
    if (view.count == 2) {
        // RECORD order is the picture order, so an overlay drawn over
        // the frame shows the rows in the order the frame laid them -
        // and a test that sorted them would be testing the sort.
        CHECK(view[0].id == first);
        CHECK(view[1].id == second);
    }
}

// ============================================================================
// HALF 2 - the draw, through the recording stub
// ============================================================================

TEST_CASE("debug overlay: nothing to draw draws nothing") {
    GuiContext gui;
    const ChromeTheme theme;
    stub.reset();
    // Recording off and no focus, no clip: the overlay must be a no-op
    // - not even a layer change - so a host that calls it every frame
    // with the switch off gets exactly the frame it had.
    ws::ui::gui::draw_debug_overlay(gui, theme);
    CHECK(stub.lines == 0);
    CHECK(stub.quads == 0);
    CHECK(stub.rounded == 0);
    // The layer is part of "the frame it had": moving the layer to draw
    // an empty overlay would still disturb what anything drawn after it
    // lands over.
    CHECK(stub.layer_sets == 0);
}

TEST_CASE("debug overlay: a recorded row draws four edges and no face") {
    GuiContext gui;
    gui.set_debug_recording(true);

    const ChromeTheme theme;
    const Rect row{0.0f, 0.0f, 200.0f, 24.0f};
    gui.begin_frame(resting());
    const WidgetId id = gui.ids().id("Boxed");
    (void)gui.state(id, row);
    gui.end_frame();

    stub.reset();
    ws::ui::gui::draw_debug_overlay(gui, theme);
    // Four edges per boxed rect (a box is four ribbons), and NOTHING
    // else: the overlay annotates the screen, it does not repaint it.
    // Zero quads is the point - r2d::draw_rounded_outline's second quad
    // is a face in the surface colour that masks the middle, and an
    // overlay that masked each widget would erase the very screen it is
    // annotating. Four draw_lines carry no face colour at all.
    CHECK(stub.lines == 4);
    CHECK(stub.quads == 0);
    CHECK(stub.rounded == 0);
    CHECK(stub.texts == 0);
}

TEST_CASE("debug overlay: it draws at the toast stratum") {
    GuiContext gui;
    gui.set_debug_recording(true);

    const ChromeTheme theme;
    const Rect row{0.0f, 0.0f, 200.0f, 24.0f};
    gui.begin_frame(resting());
    const WidgetId id = gui.ids().id("Above");
    (void)gui.state(id, row);
    gui.end_frame();

    stub.reset();
    ws::ui::gui::draw_debug_overlay(gui, theme_of());
    // Above base, popup, tooltip and modal alike: the overlay has to be
    // usable while debugging the very modal it sits on top of, and it
    // gets there through the gui's own layer scope. The MAX layer is
    // what says it drew there - end_layer restores the enclosing stratum
    // on the way out, which is exactly why the host's own stack survives.
    const int toast = static_cast<int>(ws::ui::gui::Layer::toast);
    CHECK(stub.max_layer == static_cast<std::uint32_t>(toast));
    CHECK(gui.current_layer() == ws::ui::gui::Layer::base);
}

TEST_CASE("debug overlay: the focus rect draws even with recording off") {
    GuiContext gui;
    const ChromeTheme theme;
    const Rect row{0.0f, 0.0f, 200.0f, 24.0f};
    gui.begin_frame(resting());
    const WidgetId id = gui.ids().id("Keyboard");
    // Focus BEFORE the hit-test: state() latches the focused widget's
    // own bounds as it runs (the same latch the scroll panel reads for
    // the into-view shift), which is the rect focused_bounds() hands
    // back afterwards. Order is the whole case - set after, and the
    // finger points at nothing.
    gui.register_focusable(id);
    gui.set_focus(id);
    CHECK(gui.is_focused(id));
    (void)gui.state(id, row);
    gui.end_frame();
    REQUIRE(gui.focused_bounds() != nullptr);

    stub.reset();
    ws::ui::gui::draw_debug_overlay(gui, theme);
    // The one fact the overlay publishes with the ring OFF: the focus
    // rect is a question it is asked more than any other ("which widget
    // has the keyboard"), and it costs the host nothing to ask for -
    // GuiContext's live accessor, no ring, no allocation.
    CHECK(stub.lines == 4);
    CHECK(stub.layer_sets >= 1);
}

TEST_CASE("debug overlay: the ring's warn-once flag rides the shared seam") {
    // The one process-global flag the overlay owns declares in
    // debug_overlay.cpp and rides gui.h's extern seam, exactly like the
    // census's and semantics' - so reset_warn_once() re-arms it and a
    // test sees the warning once per test too. A flag left tripped by
    // one case is a case order nobody can rely on.
    ws::ui::gui::reset_warn_once();
    CHECK(!ws::ui::gui::detail::debug_ring_full_warned);
    ws::ui::gui::reset_warn_once();
    CHECK(!ws::ui::gui::detail::debug_ring_full_warned);
}

TEST_CASE("debug overlay: the cap degrades loudly, not silently") {
    GuiContext gui;
    gui.set_debug_recording(true);
    const Rect r{0.0f, 0.0f, 8.0f, 8.0f};
    ws::ui::gui::reset_warn_once();
    CHECK(!ws::ui::gui::detail::debug_ring_full_warned);

    // ONE frame carrying kMaxDebugRingEntries + 8 hit-tests: a distinct
    // id per call (an indexed scope is the immediate-mode spelling for a
    // list's rows, so this is the shape a real 512-row grid has), all
    // inside one begin_frame because the ring is a per-frame table.
    gui.begin_frame(resting());
    const int total = ws::ui::gui::kMaxDebugRingEntries + 8;
    for (int i = 0; i < total; ++i) {
        gui.ids().push(i);
        const WidgetId id = gui.ids().id("cell");
        (void)gui.state(id, r);
        gui.ids().pop();
    }
    gui.end_frame();

    // The ring holds exactly kMaxDebugRingEntries; the 8 past it are
    // DROPPED - never a reallocation, never an overwrite of the rows the
    // frame already recorded. The ring's `overflowed` bit is the internal
    // record; the observable is the drop being NAMED once, exactly as
    // T7's semantic cap is (SemanticView keeps the same privacy, for the
    // same reason: a window is a pointer and a count, and a consumer that
    // lost rows hears it in the log).
    CHECK(gui.debug_ring().count == ws::ui::gui::kMaxDebugRingEntries);
    CHECK(ws::ui::gui::detail::debug_ring_full_warned);
    ws::ui::gui::reset_warn_once();
}