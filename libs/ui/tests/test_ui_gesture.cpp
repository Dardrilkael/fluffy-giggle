// The T9 gesture suite: the additive WidgetPaint flag bits and the
// ChromeTheme double_click_time metric.
//
// Three halves, and they are tested differently on purpose:
//
//   1. THE SURFACE (the additive contract) is asserted on a hand-built
//      value: every new bit defaults inert, and a struct that grew by
//      appending still constructible field-by-field the way an old skin
//      does. This is the half that must not break anything, so it is
//      tested without a frame at all.
//
//   2. THE FOCUS EDGES run through real GuiContext frames - the only way
//      a transition can be observed, since an edge is a change and a
//      change needs two frames. Every mover of the focus (a press claim,
//      Tab, set_focus, press-elsewhere, a veil) is driven, because the
//      claim is that the pair reports for ALL of them without any of them
//      knowing it exists.
//
//   3. THE PAIR CLOCK runs through the composed widget's own two calls -
//      button_behavior then fold_double_click, in the order button()
//      makes them - so what ships is what is measured, not a private
//      spelling of it. Frames are hand-built with explicit dt_seconds:
//      the window is a TIME window, so a suite that left the clock at 0
//      would make every press pair look like a double click and prove
//      nothing.
//
// The fourth thing pinned down is the part that must NOT exist yet: the
// drag bits ship surface-only, and the suite asserts they stay inert so
// nobody mistakes an unfilled field for a live one.

#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <ws/ui/gui/gui_context.hpp>
#include <ws/ui/gui/layout_cursor.hpp>
#include <ws/ui/gui/theme.hpp>
#include <ws/ui/gui/theme_data.hpp>
#include <ws/ui/gui/theme_json.hpp>
#include <ws/ui/gui/widgets.hpp>

#include "gui/widgets_detail.hpp"

#include <cmath>
#include <string>

namespace {

using ws::ui::gui::ButtonResult;
using ws::ui::gui::ChromeTheme;
using ws::ui::gui::GuiContext;
using ws::ui::gui::HitTest;
using ws::ui::gui::LayoutCursor;
using ws::ui::gui::Rect;
using ws::ui::gui::WidgetId;
using ws::ui::gui::WidgetPaint;
using ws::ui::gui::WidgetState;

// The stock chrome: the pair window and the pixel tolerance both come
// off it, so a case that wants different ones edits a copy.
const ChromeTheme& theme_of() {
    return ws::ui::gui::kDefaultChrome;
}

// One laid-out button: a panel wide enough for one row, and the row's
// own rect. The harness is rebuilt per frame (layout is frame data), so
// the id and the rect stay identical across a scenario's frames.
struct RowSpot {
    Rect rect;
    WidgetId id;
};

RowSpot one_button(GuiContext& gui, float width = 100.0f) {
    LayoutCursor layout;
    const Rect panel{0.0f, 0.0f, 300.0f, 200.0f};
    (void)layout.begin_panel(panel, 0.0f);
    const Rect rect = layout.next(width, theme_of().control_height);
    (void)layout.end_panel();
    const WidgetId id = gui.ids().id("Tap");
    return {rect, id};
}

// The resting frame: pointer parked nowhere near anything, a clock that
// DOES advance. The clock matters - a suite driving dt 0 would report a
// pair on any two presses however far apart they were.
ws::input::InputFrame resting(float dt = 1.0f / 60.0f) {
    ws::input::InputFrame frame;
    frame.mouse_x = -1000.0f;
    frame.mouse_y = -1000.0f;
    frame.mouse_present = true;
    frame.dt_seconds = dt;
    return frame;
}

// A press frame at (x, y): the EDGE (mouse_pressed) plus the held state
// (mouse_down), which is what claims a row's pointer.
ws::input::InputFrame press_at(float x, float y, float dt = 1.0f / 60.0f) {
    ws::input::InputFrame frame = resting(dt);
    frame.mouse_x = x;
    frame.mouse_y = y;
    frame.mouse_down[ws::input::mouse::kLeft] = true;
    frame.mouse_pressed[ws::input::mouse::kLeft] = true;
    return frame;
}

// A hover frame with the button up: the pointer over the row, nothing
// pressed. This is the state a window ages through.
ws::input::InputFrame over_at(float x, float y, float dt = 1.0f / 60.0f) {
    ws::input::InputFrame frame = resting(dt);
    frame.mouse_x = x;
    frame.mouse_y = y;
    return frame;
}

// A button's two shipped halves, in the order button() calls them. This
// is the measured path, not a private spelling of it: button_behavior
// (which owns the fold that fills the edges) and then the composed
// widget's own double-click fold.
ButtonResult fold_button(GuiContext& gui, const RowSpot& spot,
                         const ChromeTheme& theme) {
    ButtonResult result = ws::ui::gui::button_behavior(gui, spot.id, spot.rect);
    ws::ui::gui::fold_double_click(gui, spot.id, result, theme);
    return result;
}

// The point inside a row that a press aims at.
void press_point(const Rect& r, float& x, float& y) {
    x = r.x + r.width * 0.5f;
    y = r.y + r.height * 0.5f;
}

}  // namespace

// ============================================================================
// HALF 1 - the surface: every new bit defaults inert
// ============================================================================

TEST_CASE("gesture: a hand-built WidgetPaint carries every new bit inert") {
    // The additive contract, stated as a test: a look that never heard of
    // T9 builds the same struct it built before and paints the same row.
    const WidgetPaint paint;
    CHECK(paint.state == WidgetState::Disabled);
    CHECK(paint.focused == false);
    CHECK(paint.hit.hovered == false);
    CHECK(paint.hit.pressed == false);
    CHECK(paint.hit.clicked == false);
    CHECK(paint.hover_t == -1.0f);

    // T9's seven, all inert:
    CHECK(paint.focus_gained == false);
    CHECK(paint.focus_lost == false);
    CHECK(paint.drag_started == false);
    CHECK(paint.drag_stopped == false);
    CHECK(paint.drag_dx == 0.0f);
    CHECK(paint.drag_dy == 0.0f);
    CHECK(paint.double_clicked == false);
}

TEST_CASE("gesture: an old aggregate initializer still compiles and reads") {
    // A skin that spells its paint field-by-field, in the frozen order,
    // names the first four members and leaves the rest defaulted - which
    // is exactly what "append, never renumber" guarantees it may do.
    const WidgetPaint old{WidgetState::Hovered, true, HitTest{}, 0.75f};
    CHECK(old.state == WidgetState::Hovered);
    CHECK(old.focused == true);
    CHECK(old.hover_t == 0.75f);
    CHECK(old.focus_gained == false);
    CHECK(old.focus_lost == false);
    CHECK(old.double_clicked == false);
    CHECK(old.drag_started == false);
    CHECK(old.drag_dx == 0.0f);
    CHECK(old.drag_dy == 0.0f);

    // And the derived result structs a frozen painter row takes by
    // reference: they grew too, and a skin's aggregate spelling of one
    // still fills the base's four and defaults the rest.
    const ButtonResult result{old};
    CHECK(result.clicked == false);
    CHECK(result.state == WidgetState::Hovered);
    CHECK(result.focus_gained == false);
    CHECK(result.double_clicked == false);
}

TEST_CASE("gesture: the theme's pair window is a metric, not a literal") {
    const ChromeTheme& t = theme_of();
    // A real number a skin can tune, in the timings' own band - longer
    // than a menu's open delay, shorter than a long press.
    CHECK(t.double_click_time > 0.0f);
    CHECK(t.double_click_time < t.long_press_time);

    // scaled() carries it AS-IS: it is seconds, not pixels. A denser
    // screen does not make a user's second click faster, and multiplying
    // it by the scale factor would make it impossible on a phone.
    const ChromeTheme big = t.scaled(3.0f);
    CHECK(big.double_click_time == t.double_click_time);
    CHECK(big.drag_threshold == t.drag_threshold * 3.0f);  // the pixel half
                                                          // does scale
    const ChromeTheme same = t.scaled(1.0f);
    CHECK(same.double_click_time == t.double_click_time);
}

TEST_CASE("gesture: the pair window crosses the theme's text form") {
    // The metric is serialized like every other member, so a hand-edited
    // theme file can tune a double-click without a recompile.
    ws::ui::gui::ThemeData doc = ws::ui::gui::default_dark();
    doc.chrome.double_click_time = 0.125f;
    const std::string text = ws::ui::gui::write_theme(doc);

    const auto back =
        ws::ui::gui::read_theme(text, ws::ui::gui::default_dark());
    REQUIRE(back.has_value());
    CHECK(back->chrome.double_click_time == 0.125f);
}

// ============================================================================
// HALF 2 - the focus edges, through real frames
// ============================================================================

TEST_CASE("gesture: a press that takes the focus reports the arrival") {
    GuiContext gui;
    const RowSpot spot = one_button(gui);
    const ChromeTheme theme = theme_of();

    float x = 0.0f;
    float y = 0.0f;
    press_point(spot.rect, x, y);

    // Frame 1: the press claims the focus AND lands on the row. The
    // arrival must report on THIS frame - a look reacting to focus
    // arriving cannot wait a frame for the edge that already happened.
    gui.begin_frame(press_at(x, y));
    const ButtonResult first = fold_button(gui, spot, theme);
    gui.end_frame();
    CHECK(first.focused);
    CHECK(first.focus_gained);
    CHECK(!first.focus_lost);
    CHECK(!first.double_clicked);
}

TEST_CASE("gesture: the frame after the arrival reports no edge at all") {
    GuiContext gui;
    const RowSpot spot = one_button(gui);
    const ChromeTheme theme = theme_of();

    float x = 0.0f;
    float y = 0.0f;
    press_point(spot.rect, x, y);

    gui.begin_frame(press_at(x, y));
    (void)fold_button(gui, spot, theme);
    gui.end_frame();

    // Frame 2: the pointer has lifted and rests over the row. The focus
    // persists (focus is state), and this is the frame that proves an
    // edge is a CHANGE: the row still has the focus, so neither edge
    // fires. A look that flared on frame 1 rests here.
    gui.begin_frame(over_at(x, y));
    const ButtonResult second = fold_button(gui, spot, theme);
    gui.end_frame();
    CHECK(second.focused);
    CHECK(!second.focus_gained);
    CHECK(!second.focus_lost);
}

TEST_CASE("gesture: the tab walk reports the arrival on the row it lands") {
    GuiContext gui;
    const RowSpot spot = one_button(gui);
    const ChromeTheme theme = theme_of();

    // Frame 1: the row runs and registers, so the frame's Tab order has
    // one entry in it. Nothing is focused yet.
    gui.begin_frame(resting());
    (void)fold_button(gui, spot, theme);
    gui.end_frame();
    CHECK(!gui.is_focused(spot.id));

    // Frame 2: Tab. The move resolves at end_frame against the frame's
    // registrations, so the edge the row reports can only be seen in
    // frame 3 - and that is the honest shape of it: the frame the key
    // ARRIVES is not the frame any widget is running to see it.
    gui.begin_frame(resting());
    (void)fold_button(gui, spot, theme);
    gui.nav_next();
    gui.end_frame();
    CHECK(gui.is_focused(spot.id));

    // Frame 3: the row runs again, and this time the frame-start
    // snapshot differs from the focus it now holds - the arrival.
    gui.begin_frame(resting());
    const ButtonResult third = fold_button(gui, spot, theme);
    gui.end_frame();
    CHECK(third.focused);
    CHECK(third.focus_gained);
    CHECK(!third.focus_lost);
}

TEST_CASE("gesture: set_focus reports both edges on one frame") {
    GuiContext gui;
    const RowSpot spot = one_button(gui);
    const ChromeTheme theme = theme_of();

    gui.begin_frame(resting());
    (void)fold_button(gui, spot, theme);
    gui.end_frame();

    // Give the row the focus out of band, then take it away in frame 1.
    // The snapshot at frame 1's begin is "spot", and the focus by the
    // time the row runs is nothing - so it lost it.
    gui.set_focus(spot.id);
    CHECK(gui.is_focused(spot.id));

    gui.begin_frame(resting());
    gui.set_focus(ws::ui::gui::kInvalidWidgetId);
    const ButtonResult cleared =
        fold_button(gui, spot, theme);
    gui.end_frame();
    CHECK(!cleared.focused);
    CHECK(cleared.focus_lost);
    CHECK(!cleared.focus_gained);
}

TEST_CASE("gesture: press elsewhere reports the departure") {
    GuiContext gui;
    const RowSpot spot = one_button(gui);
    const ChromeTheme theme = theme_of();

    float x = 0.0f;
    float y = 0.0f;
    press_point(spot.rect, x, y);
    gui.begin_frame(press_at(x, y));
    (void)fold_button(gui, spot, theme);
    gui.end_frame();
    CHECK(gui.is_focused(spot.id));

    // Frame 2: the press LIFTS. A held press owns the capture (a press
    // that slips off its row keeps the focus it took), so "clicking
    // elsewhere" begins with letting go - and lifting alone is not a
    // press anywhere, so the focus stands and the row reports no edge.
    ws::input::InputFrame lift = resting();
    lift.mouse_x = x;
    lift.mouse_y = y;
    lift.mouse_down[ws::input::mouse::kLeft] = true;   // still held...
    lift.mouse_pressed[ws::input::mouse::kLeft] = false;
    lift.mouse_released[ws::input::mouse::kLeft] = true;  // ...but not now
    gui.begin_frame(lift);
    const ButtonResult lifted = fold_button(gui, spot, theme);
    gui.end_frame();
    CHECK(lifted.focused);
    CHECK(!lifted.focus_lost);
    CHECK(gui.is_focused(spot.id));

    // Frame 3: a fresh press on empty space. end_frame's press-elsewhere
    // rule fires here, AFTER the row ran, so the row this frame still
    // holds the focus and reports nothing - and the clear is stamped at
    // the write, which is what lets it be seen at all: the rule runs
    // where no widget is running to look.
    ws::input::InputFrame elsewhere = resting();
    elsewhere.mouse_x = 290.0f;
    elsewhere.mouse_y = 190.0f;
    elsewhere.mouse_down[ws::input::mouse::kLeft] = true;
    elsewhere.mouse_pressed[ws::input::mouse::kLeft] = true;
    gui.begin_frame(elsewhere);
    const ButtonResult during = fold_button(gui, spot, theme);
    gui.end_frame();
    CHECK(during.focused);
    CHECK(!during.focus_lost);
    CHECK(during.focus_gained == false);
    CHECK(!gui.is_focused(spot.id));

    // Frame 4: the row runs into the stamped departure. This is the frame
    // the edge belongs to - the clear happened at end_frame's resolve, so
    // the edge is remembered across exactly one frame and lands here.
    gui.begin_frame(resting());
    const ButtonResult after = fold_button(gui, spot, theme);
    gui.end_frame();
    CHECK(!after.focused);
    CHECK(after.focus_lost);
    CHECK(!after.focus_gained);
    CHECK(!after.double_clicked);

    // Frame 5: the edge is spent. A transition is one frame, always.
    gui.begin_frame(resting());
    const ButtonResult settled = fold_button(gui, spot, theme);
    gui.end_frame();
    CHECK(!settled.focused);
    CHECK(!settled.focus_lost);
    CHECK(!settled.focus_gained);
}

TEST_CASE("gesture: a disabled row rises through neither edge") {
    GuiContext gui;
    const RowSpot spot = one_button(gui);
    const ChromeTheme theme = theme_of();

    float x = 0.0f;
    float y = 0.0f;
    press_point(spot.rect, x, y);

    // A press on a dead row: it registers no focusable, so it never held
    // the focus and never will. The pair of edges must not fire for it.
    gui.begin_frame(press_at(x, y));
    ButtonResult dead = button_behavior(gui, spot.id, spot.rect, true);
    ws::ui::gui::fold_double_click(gui, spot.id, dead, theme);
    gui.end_frame();
    CHECK(dead.state == WidgetState::Disabled);
    CHECK(!dead.focus_gained);
    CHECK(!dead.focus_lost);
    CHECK(!dead.double_clicked);
    CHECK(!gui.is_focused(spot.id));
}

// ============================================================================
// HALF 3 - the pair clock
// ============================================================================

TEST_CASE("gesture: two presses inside the window is one pair") {
    GuiContext gui;
    const RowSpot spot = one_button(gui);
    const ChromeTheme theme = theme_of();

    float x = 0.0f;
    float y = 0.0f;
    press_point(spot.rect, x, y);

    // Press 1: opens the window, reports nothing.
    gui.begin_frame(press_at(x, y));
    const ButtonResult one = fold_button(gui, spot, theme);
    gui.end_frame();
    CHECK(!one.double_clicked);

    // Release: the pointer comes up over the row. Nothing yet - the pair
    // is decided on the press, not the lift.
    ws::input::InputFrame release = over_at(x, y);
    release.mouse_released[ws::input::mouse::kLeft] = true;
    gui.begin_frame(release);
    const ButtonResult lifted =
        fold_button(gui, spot, theme);
    gui.end_frame();
    CHECK(!lifted.double_clicked);
    CHECK(lifted.hit.clicked);  // the first press's own click still lands

    // Press 2, same spot, one short frame later: the pair.
    gui.begin_frame(press_at(x, y, 1.0f / 60.0f));
    const ButtonResult two =
        fold_button(gui, spot, theme);
    gui.end_frame();
    CHECK(two.double_clicked);
    // Reported on the PRESS frame, while the release has not happened:
    // a look answering a double-click gets to answer it before the click
    // it is double-reporting.
    CHECK(!two.hit.clicked);
}

TEST_CASE("gesture: the window is the theme's metric, and it is obeyed") {
    // Two presses the same distance apart, one pair and one not - the
    // only thing that changed is how long the theme says the window is.
    // This is what proves the fold READS the metric rather than carrying
    // a literal of its own.
    const float dt = 0.1f;  // 10 frames of 0.1s = 1s between the presses
    auto pair_after_gap = [&](float window) {
        GuiContext gui;
        const RowSpot spot = one_button(gui);
        ChromeTheme theme = theme_of();
        theme.double_click_time = window;

        float x = 0.0f;
        float y = 0.0f;
        press_point(spot.rect, x, y);

        gui.begin_frame(press_at(x, y, dt));
        (void)fold_button(gui, spot, theme);
        gui.end_frame();
        for (int i = 0; i < 10; ++i) {
            gui.begin_frame(over_at(x, y, dt));
            (void)fold_button(gui, spot, theme);
            gui.end_frame();
        }
        gui.begin_frame(press_at(x, y, dt));
        const ButtonResult second =
            fold_button(gui, spot, theme);
        gui.end_frame();
        return second.double_clicked;
    };

    // 1s elapsed (plus the frame the second press lands on) is outside a
    // 0.3s window...
    CHECK(!pair_after_gap(0.3f));
    // ...and comfortably inside a 2s one.
    CHECK(pair_after_gap(2.0f));
}

TEST_CASE("gesture: the pixel window is the drag threshold") {
    // A wide time window so the pair is decided by PIXELS alone, and a
    // tolerance big enough to reason about. One fresh context per case so
    // the two runs cannot see each other's clock.
    ChromeTheme theme = theme_of();
    theme.double_click_time = 5.0f;
    theme.drag_threshold = 4.0f;

    auto pair_with_drift = [&](float dx) {
        GuiContext gui;
        const RowSpot spot = one_button(gui);
        float x = 0.0f;
        float y = 0.0f;
        press_point(spot.rect, x, y);

        gui.begin_frame(press_at(x, y));
        (void)fold_button(gui, spot, theme);
        gui.end_frame();
        // Press again, the cursor having drifted dx from where the first
        // press landed - and drift in x only, so y cannot be the axis
        // that decides it.
        gui.begin_frame(press_at(x + dx, y));
        const ButtonResult moved =
            fold_button(gui, spot, theme);
        gui.end_frame();
        return moved.double_clicked;
    };

    // 4 px is exactly drag_threshold, and the test is "within or equal
    // to", so it is a pair; half a pixel past it is not, and a cursor
    // that has plainly gone somewhere else is not either.
    CHECK(pair_with_drift(theme.drag_threshold));
    CHECK(!pair_with_drift(theme.drag_threshold + 0.5f));
    CHECK(!pair_with_drift(theme.drag_threshold * 10.0f));
}

TEST_CASE("gesture: a press on another row is not a pair on this one") {
    // The window is per widget, so the second press has to land on the
    // SAME row. Two rows, two ids, two presses - and the second row
    // reports a fresh pair of its own, not the first row's.
    GuiContext gui;
    const ChromeTheme theme = theme_of();

    LayoutCursor layout;
    const Rect panel{0.0f, 0.0f, 300.0f, 200.0f};
    (void)layout.begin_panel(panel, 0.0f);
    const Rect r1 = layout.next(100.0f, theme.control_height);
    const Rect r2 = layout.next(100.0f, theme.control_height);
    (void)layout.end_panel();
    // Two labels, so two ids: the clock is keyed by widget, and a clock
    // keyed by label would make this whole case vacuous.
    const WidgetId id1 = gui.ids().id("TapA");
    const WidgetId id2 = gui.ids().id("TapB");
    REQUIRE(id1 != id2);

    const float x1 = r1.x + 10.0f;
    const float y1 = r1.y + r1.height * 0.5f;
    const float x2 = r2.x + 10.0f;
    const float y2 = r2.y + r2.height * 0.5f;

    gui.begin_frame(press_at(x1, y1));
    ButtonResult a = button_behavior(gui, id1, r1);
    ws::ui::gui::fold_double_click(gui, id1, a, theme);
    gui.end_frame();
    CHECK(!a.double_clicked);

    gui.begin_frame(press_at(x2, y2));
    ButtonResult b = button_behavior(gui, id2, r2);
    ws::ui::gui::fold_double_click(gui, id2, b, theme);
    gui.end_frame();
    CHECK(!b.double_clicked);  // a different widget, so a different clock

    // And the mirror, so the case proves the clock is per widget rather
    // than merely reporting false: pressing row A twice IS a pair.
    gui.begin_frame(press_at(x1, y1));
    ButtonResult a2 = button_behavior(gui, id1, r1);
    ws::ui::gui::fold_double_click(gui, id1, a2, theme);
    gui.end_frame();
    CHECK(a2.double_clicked);
}

TEST_CASE("gesture: the third press is a new pair, not a repeat") {
    GuiContext gui;
    const RowSpot spot = one_button(gui);
    const ChromeTheme theme = theme_of();

    float x = 0.0f;
    float y = 0.0f;
    press_point(spot.rect, x, y);

    auto press = [&](float dt) {
        gui.begin_frame(press_at(x, y, dt));
        const ButtonResult r = fold_button(gui, spot, theme);
        gui.end_frame();
        return r;
    };

    CHECK(!press(1.0f / 60.0f).double_clicked);  // 1: opens
    CHECK(press(1.0f / 60.0f).double_clicked);  // 2: the pair
    // 3: the pair is spent, so this is the FIRST press of the next pair.
    // It reports nothing - a consumer counting flags sees two pairs in
    // four presses, not a triple it has to interpret.
    CHECK(!press(1.0f / 60.0f).double_clicked);
    CHECK(press(1.0f / 60.0f).double_clicked);  // 4: that pair
}

TEST_CASE("gesture: a spent pair does not survive a long idle") {
    // The sentinel and the window's expiry are the same rule seen from
    // two sides: after double_click_time passes with no press, a row that
    // is pressed once more reports a fresh pair, not a stale one.
    GuiContext gui;
    const RowSpot spot = one_button(gui);
    const ChromeTheme theme = theme_of();

    float x = 0.0f;
    float y = 0.0f;
    press_point(spot.rect, x, y);

    gui.begin_frame(press_at(x, y));
    (void)fold_button(gui, spot, theme);
    gui.end_frame();

    // 5s of idling with the pointer parked off the row entirely - the
    // clock must close itself even though nothing touches this widget.
    for (int i = 0; i < 300; ++i) {
        gui.begin_frame(resting(1.0f / 60.0f));
        (void)fold_button(gui, spot, theme);
        gui.end_frame();
    }

    gui.begin_frame(press_at(x, y));
    const ButtonResult late = fold_button(gui, spot, theme);
    gui.end_frame();
    CHECK(!late.double_clicked);
}

// ============================================================================
// HALF 4 - the drag bits ship surface only
// ============================================================================

TEST_CASE("gesture: the drag bits stay inert through a real drag frame") {
    // T9 adds the four drag fields to WidgetPaint and fills none of them:
    // a producer needs gesture memory GuiContext does not keep, which is
    // hit-testing machinery and out of an additive task's reach. The
    // suite pins that they stay inert so an unfilled field can never read
    // as a live one.
    GuiContext gui;
    const RowSpot spot = one_button(gui);
    const ChromeTheme theme = theme_of();

    float x = 0.0f;
    float y = 0.0f;
    press_point(spot.rect, x, y);

    gui.begin_frame(press_at(x, y));
    (void)fold_button(gui, spot, theme);
    gui.end_frame();

    // A held press dragged well past drag_threshold: the row is active
    // and pressed, which is exactly the state a drag being tracked would
    // report.
    ws::input::InputFrame dragged = over_at(x + 80.0f, y + 40.0f);
    dragged.mouse_down[ws::input::mouse::kLeft] = true;
    gui.begin_frame(dragged);
    const ButtonResult moved =
        fold_button(gui, spot, theme);
    gui.end_frame();
    CHECK(moved.hit.pressed);
    CHECK(!moved.drag_started);
    CHECK(!moved.drag_stopped);
    CHECK(moved.drag_dx == 0.0f);
    CHECK(moved.drag_dy == 0.0f);
}