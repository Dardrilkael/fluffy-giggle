// The T7 semantics suite. The layer has TWO switches (semantics.hpp's
// header comment spells them), and this file tests both halves:
//
//   1. EVERY BUILD, COMPILE SWITCH OFF. The machinery - the frame table,
//      the lazy allocation, the per-frame reset, the 512 cap with its
//      overflow flag, the read-only window's accessors - is exercised
//      through the public GuiContext API directly
//      (set_semantics_enabled / push_semantic / semantics). Those
//      members exist and work whether or not the emission is compiled
//      in, which is exactly what keeps a screen-reader consumer
//      linkable in a build where the widgets were compiled out, and
//      what lets a host test the layer without configuring the whole
//      workspace differently.
//
//   2. WS_UI_SEMANTICS=1 ONLY (the second half, #if-gated below). The
//      EMISSION: that a composed widget call publishes one node per
//      call, with the right role, the caller's own label pointer
//      (borrowed, not copied), the layout rect untouched by any clip,
//      and the state bits its own WidgetPaint already carries. That
//      half exists only in a build configured with the flag, because
//      the switch is build-wide: the widget TUs and the consumer must
//      agree, the way any ABI-relevant definition does.
//
// What this file does NOT try to do is prove the widgets are still
// correct - that is every existing gui suite's job, and T7 changes no
// widget behavior. It proves the annotation is FAITHFUL to the
// behavior it annotates: same id, same rect, same state.

#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <ws/ui/gui/gui_context.hpp>
#include <ws/ui/gui/layout_cursor.hpp>
#include <ws/ui/gui/semantics.hpp>
#include <ws/ui/gui/theme.hpp>
#include <ws/ui/gui/widgets.hpp>

#include "gui/gui.h"
#include "ui_gui_stub.hpp"

#include <array>
#include <cstdint>
#include <vector>

namespace {

using ws::ui::gui::GuiContext;
using ws::ui::gui::kInvalidWidgetId;
using ws::ui::gui::kMaxSemanticNodes;
using ws::ui::gui::LayoutCursor;
using ws::ui::gui::Rect;
using ws::ui::gui::Role;
using ws::ui::gui::SemanticNode;
using ws::ui::gui::SemanticState;
using ws::ui::gui::SemanticView;
using ws::ui::gui::WidgetId;
using ws::ui::gui_test::stub;

// A pointer nowhere near any widget, so nothing claims and no hover
// builds: an annotation frame is drawn by a resting widget.
ws::input::InputFrame resting() {
    ws::input::InputFrame frame;
    frame.mouse_x = -1000.0f;
    frame.mouse_y = -1000.0f;
    frame.mouse_present = true;
    return frame;
}

// Count the nodes a frame published, by role. The cap is the only
// number this suite trusts, so the walk is trivial.
int count_role(const SemanticView& view, Role role) {
    int n = 0;
    for (const SemanticNode& node : view) {
        if (node.role == role) {
            ++n;
        }
    }
    return n;
}

// The first node of a role, or nullptr. Helper for the few assertions
// that only inspect one node, so a stray extra does not fail a case
// that never asked about it.
const SemanticNode* first_of(const SemanticView& view, Role role) {
    for (const SemanticNode& node : view) {
        if (node.role == role) {
            return &node;
        }
    }
    return nullptr;
}

}  // namespace

// ============================================================================
// HALF 1 - the machinery, in EVERY build
// ============================================================================

TEST_CASE("semantics: off twice over by default") {
    GuiContext gui;
    // The runtime switch follows the compile switch's default: a
    // context nobody enabled publishes nothing, so the one allocation
    // behind the table is never taken and the frame table stays null.
    CHECK(!gui.semantics_enabled());
    CHECK(gui.semantics().empty());
    CHECK(gui.semantics().nodes == nullptr);
    CHECK(gui.semantics().count == 0);
}

TEST_CASE("semantics: a context that never enables owns no allocation") {
    GuiContext gui;
    // The lazy-storage contract, stated as an observable: with the
    // layer off, pushes are refused (they return -1) and the frame
    // table is never allocated, so a host paying nothing for the layer
    // pays nothing for the memory either. The machinery is identical
    // in both configurations - only the widgets' willingness to call
    // it differs.
    const WidgetId id = gui.ids().id("test");
    const Rect bounds{0.0f, 0.0f, 10.0f, 10.0f};
    CHECK(gui.push_semantic(Role::button, id, bounds, "test",
                            SemanticState::none) == -1);
    CHECK(gui.semantics().empty());
}

TEST_CASE("semantics: enabling allocates and publishes the node verbatim") {
    GuiContext gui;
    gui.set_semantics_enabled(true);
    CHECK(gui.semantics_enabled());

    const WidgetId id = gui.ids().id("Save");
    const Rect bounds{4.0f, 8.0f, 60.0f, 20.0f};
    static const char kLabel[] = "Save";
    CHECK(gui.push_semantic(Role::button, id, bounds, kLabel,
                            SemanticState::disabled) == 0);

    const SemanticView view = gui.semantics();
    CHECK(view.count == 1);
    REQUIRE(view.nodes != nullptr);
    const SemanticNode& node = view[0];
    // Every field survives the round trip: the role, the state bits,
    // the id, the bounds NOT clipped or nudged, and the label as the
    // caller's own pointer rather than a copy (the borrow rule - a
    // consumer that wants to keep a label past the frame copies it).
    CHECK(node.role == Role::button);
    CHECK(node.state == SemanticState::disabled);
    CHECK(node.id.value == id.value);
    CHECK(node.bounds.x == 4.0f);
    CHECK(node.bounds.y == 8.0f);
    CHECK(node.bounds.width == 60.0f);
    CHECK(node.bounds.height == 20.0f);
    CHECK(node.label == kLabel);
    CHECK(node.value == nullptr);
}

TEST_CASE("semantics: a value string rides through as borrowed") {
    GuiContext gui;
    gui.set_semantics_enabled(true);
    static const char kLabel[] = "amount";
    static const char kValue[] = "1234";
    const WidgetId id = gui.ids().id(kLabel);
    CHECK(gui.push_semantic(Role::spin_box, id,
                            Rect{0.0f, 0.0f, 20.0f, 20.0f}, kLabel,
                            SemanticState::none, kValue) == 0);
    const SemanticNode& node = gui.semantics()[0];
    CHECK(node.role == Role::spin_box);
    CHECK(node.label == kLabel);
    CHECK(node.value == kValue);
}

TEST_CASE("semantics: the frame table resets at begin_frame") {
    GuiContext gui;
    gui.set_semantics_enabled(true);
    const WidgetId id = gui.ids().id("x");
    CHECK(gui.push_semantic(Role::panel, id, Rect{0.0f, 0.0f, 1.0f, 1.0f},
                            nullptr, SemanticState::none) == 0);
    CHECK(gui.semantics().count == 1);

    // A frame boundary is the whole lifetime: the borrow rule says a
    // label is valid until the next begin_frame, so the table MUST be
    // cleared there - a consumer holding a pointer into last frame's
    // table is a consumer holding garbage, and clearing is what makes
    // that true.
    gui.begin_frame(resting());
    CHECK(gui.semantics().empty());
    // The state survives the reset: the switch is a property of the
    // context, not of the frame.
    CHECK(gui.semantics_enabled());
}

TEST_CASE("semantics: each frame's nodes answer an order") {
    GuiContext gui;
    gui.set_semantics_enabled(true);
    const Rect r{0.0f, 0.0f, 8.0f, 8.0f};
    // Push order is publication order: a consumer reading the table as
    // a tree reads the call order the widgets made, which is the draw
    // order - the region before the controls inside it. This is the
    // one invariant the layer promises about sequence.
    static const char kNames[4][8] = {"a", "b", "c", "d"};
    for (int i = 0; i < 4; ++i) {
        CHECK(gui.push_semantic(Role::none, kInvalidWidgetId, r, kNames[i],
                                SemanticState::none) == i);
    }
    const SemanticView view = gui.semantics();
    CHECK(view.count == 4);
    for (int i = 0; i < 4; ++i) {
        CHECK(view[i].label == kNames[i]);
    }
}

TEST_CASE("semantics: the cap degrades loudly, not silently") {
    GuiContext gui;
    gui.set_semantics_enabled(true);
    const Rect r{0.0f, 0.0f, 1.0f, 1.0f};
    // The table holds kMaxSemanticNodes; a push past it is DROPPED and
    // reported - never a reallocation, never an overwrite of the node
    // the frame already published. The overflow flag is the difference
    // between "this frame really has 512 things" and "this frame ran
    // out", which a consumer must be able to tell apart without
    // scraping the log.
    //
    // Re-armed first: the flag this case trips is process-global, so the
    // case must neither depend on nor leak into what ran around it (the
    // atoms suite's capacity case rides the same seam the same way).
    ws::ui::gui::reset_warn_once();
    CHECK(!ws::ui::gui::detail::semantic_overflow_warned);
    for (int i = 0; i < kMaxSemanticNodes; ++i) {
        CHECK(gui.push_semantic(Role::group, kInvalidWidgetId, r, nullptr,
                                SemanticState::none) == i);
    }
    CHECK(gui.semantics().count == kMaxSemanticNodes);

    // One past the cap: dropped, and the table remembers it happened.
    CHECK(gui.push_semantic(Role::group, kInvalidWidgetId, r, nullptr,
                            SemanticState::none) == -1);
    CHECK(gui.semantics().count == kMaxSemanticNodes);
    // The drop is NAMED, once: the flag the seam carries tripped on the
    // push past the cap, and re-arming leaves it false for the next case
    // in this process rather than as a landmine.
    CHECK(ws::ui::gui::detail::semantic_overflow_warned);
    ws::ui::gui::reset_warn_once();
}

TEST_CASE("semantics: the window over an empty frame is a null window") {
    GuiContext gui;
    gui.set_semantics_enabled(true);
    gui.begin_frame(resting());
    const SemanticView view = gui.semantics();
    // Zero, never dangling: a range-for over an empty frame touches
    // nothing, which is the contract the consumer relies on.
    CHECK(view.empty());
    CHECK(view.nodes == nullptr);
    CHECK(view.begin() == view.end());
}

TEST_CASE("semantics: the state-bit helpers mask without a cast") {
    using ws::ui::gui::has;
    // A scoped enum with the bitwise operators a mask needs, so a call
    // site ORs two bits and a reader asks a question - the alternative
    // (an unsigned long and hand-written masks) is how these flags
    // drift.
    const SemanticState on =
        SemanticState::focused | SemanticState::checked;
    CHECK(has(on, SemanticState::focused));
    CHECK(has(on, SemanticState::checked));
    CHECK(!has(on, SemanticState::disabled));
    // A no-bit query is true of anything, which makes "is it checked"
    // safe on a node that never carried the bit.
    CHECK(has(SemanticState::none, SemanticState::none));
    // And | is the same mask twice: an idempotent OR cannot grow a
    // state past its own bits.
    CHECK((on | SemanticState::focused) == on);
}

TEST_CASE("semantics: the warn-once flag is the shared seam and it re-arms") {
    // The overflow warning rides gui.h's extern flags, which live in
    // ws::ui::gui::detail (reset_warn_once re-arms them, so a test sees
    // the warning once per test too). The machinery is at capacity, so
    // this asserts the seam itself: the flag starts false, and a context
    // that fills the table tips it. The re-arm up front is what makes the
    // case order-independent - the flag is process-global, and the case
    // above (or an earlier run's own overflow) may have tripped it.
    ws::ui::gui::reset_warn_once();
    CHECK(!ws::ui::gui::detail::semantic_overflow_warned);
    GuiContext gui;
    gui.set_semantics_enabled(true);
    const Rect r{0.0f, 0.0f, 1.0f, 1.0f};
    for (int i = 0; i < kMaxSemanticNodes + 4; ++i) {
        (void)gui.push_semantic(Role::group, kInvalidWidgetId, r, nullptr,
                                SemanticState::none);
    }
    CHECK(ws::ui::gui::detail::semantic_overflow_warned);
    // A fresh context keeps the same flag: it is a process-global
    // warn-once, per gui.h's contract, and the reset is the test's job.
    ws::ui::gui::reset_warn_once();
    CHECK(!ws::ui::gui::detail::semantic_overflow_warned);
}

// ============================================================================
// HALF 2 - the emission, when the compile switch is ON
// ============================================================================

#if WS_UI_SEMANTICS

TEST_CASE("semantics: a button publishes one node at its own row") {
    stub.reset();
    GuiContext gui;
    LayoutCursor layout;
    const ws::ui::gui::ChromeTheme theme =
        ws::ui::gui::kDefaultChrome;
    static const char kLabel[] = "Save";
    gui.set_semantics_enabled(true);
    gui.begin_frame(resting());

    // A twin cursor walks the identical panel first: the composed button
    // takes a WIDTH and reserves its OWN row (begin_widget_row's
    // theme.control_height), so the rect under test is a row this case
    // must not reserve on the real cursor. The probe says which row that
    // will be, and the node has to agree with it.
    LayoutCursor probe;
    (void)probe.begin_panel(Rect{0.0f, 0.0f, 200.0f, 300.0f}, 0.0f);
    const Rect row = probe.next(80.0f, theme.control_height);
    probe.end_panel();

    (void)layout.begin_panel(Rect{0.0f, 0.0f, 200.0f, 300.0f}, 0.0f);
    const WidgetId id = gui.ids().id(kLabel);
    (void)ws::ui::gui::button(gui, layout, theme, kLabel, 80.0f);
    layout.end_panel();
    gui.end_frame();

    const SemanticView view = gui.semantics();
    CHECK(count_role(view, Role::button) == 1);
    const SemanticNode* node = first_of(view, Role::button);
    REQUIRE(node != nullptr);
    // The id is the button's OWN - the same id the hit-test, the focus
    // ladder and the state table use - so a consumer can drive the
    // widget through a handle it already has.
    CHECK(node->id.value == id.value);
    // The bounds are the composed widget's layout rect: the one
    // begin_widget_row reserved, clipped by nothing. A consumer that
    // wants what the pointer can reach intersects with the hit clip.
    CHECK(node->bounds.width == row.width);
    CHECK(node->bounds.height == row.height);
    CHECK(node->bounds.x == row.x);
    CHECK(node->bounds.y == row.y);
    // The label is BORROWED: the caller's own string pointer, not a
    // copy, not a fit into a scratch.
    CHECK(node->label == kLabel);
    // A resting button carries no state bits - and its value slot is
    // null, because a button says nothing.
    CHECK(node->state == SemanticState::none);
    CHECK(node->value == nullptr);
}

TEST_CASE("semantics: a checkbox reports checked") {
    stub.reset();
    GuiContext gui;
    LayoutCursor layout;
    const ws::ui::gui::ChromeTheme theme = ws::ui::gui::kDefaultChrome;
    static const char kLabel[] = "enabled";
    bool on = true;
    gui.set_semantics_enabled(true);
    gui.begin_frame(resting());

    (void)layout.begin_panel(Rect{0.0f, 0.0f, 200.0f, 300.0f}, 0.0f);
    // No reserved row here either: the composed widget reserves its own.
    (void)ws::ui::gui::checkbox(gui, layout, theme, kLabel, on);
    layout.end_panel();
    gui.end_frame();

    const SemanticNode* node = first_of(gui.semantics(), Role::check_box);
    REQUIRE(node != nullptr);
    // The bit a screen reader needs from a check box, taken from the
    // caller's bool rather than re-derived: the layer ANNOTATES the
    // behavior, it does not reimplement it.
    CHECK(ws::ui::gui::has(node->state, SemanticState::checked));
    CHECK(!ws::ui::gui::has(node->state, SemanticState::disabled));
    CHECK(node->label == kLabel);
}

TEST_CASE("semantics: a disabled scope's widgets report disabled") {
    stub.reset();
    GuiContext gui;
    LayoutCursor layout;
    const ws::ui::gui::ChromeTheme theme = ws::ui::gui::kDefaultChrome;
    static const char kLabel[] = "dead";
    gui.set_semantics_enabled(true);
    gui.begin_frame(resting());

    (void)layout.begin_panel(Rect{0.0f, 0.0f, 200.0f, 300.0f}, 0.0f);
    gui.begin_disabled(true);
    (void)ws::ui::gui::button(gui, layout, theme, kLabel, 60.0f);
    gui.end_disabled();
    layout.end_panel();
    gui.end_frame();

    const SemanticNode* node = first_of(gui.semantics(), Role::button);
    REQUIRE(node != nullptr);
    // The disabled bit rides WidgetState::Disabled the paint already
    // carried, so a locked scope publishes as inert exactly as it drew.
    CHECK(ws::ui::gui::has(node->state, SemanticState::disabled));
}

TEST_CASE("semantics: the frame table clears between frames") {
    stub.reset();
    GuiContext gui;
    LayoutCursor layout;
    const ws::ui::gui::ChromeTheme theme = ws::ui::gui::kDefaultChrome;
    static const char kLabel[] = "twice";
    gui.set_semantics_enabled(true);

    gui.begin_frame(resting());
    (void)layout.begin_panel(Rect{0.0f, 0.0f, 200.0f, 300.0f}, 0.0f);
    (void)ws::ui::gui::button(gui, layout, theme, kLabel, 60.0f);
    layout.end_panel();
    gui.end_frame();
    CHECK(count_role(gui.semantics(), Role::button) == 1);

    // A second frame with the SAME widget republishes ONE node, not
    // two: the widget's composed function runs once per frame, so the
    // caller's one-node-per-call contract holds and the table is the
    // frame's, not the process's.
    gui.begin_frame(resting());
    (void)layout.begin_panel(Rect{0.0f, 0.0f, 200.0f, 300.0f}, 0.0f);
    (void)ws::ui::gui::button(gui, layout, theme, kLabel, 60.0f);
    layout.end_panel();
    gui.end_frame();
    CHECK(count_role(gui.semantics(), Role::button) == 1);
}

TEST_CASE("semantics: the compile switch can be read back as a constant") {
    // The switch is a BUILD-WIDE definition (semantics.hpp): this case
    // pins that a consumer can #if on it the same way the widgets do,
    // so an adapter TU and the widget TU it reads cannot disagree.
    // In this configuration it is ON, which is what the emission cases
    // above need.
    CHECK(WS_UI_SEMANTICS == 1);
}

#else  // WS_UI_SEMANTICS

TEST_CASE("semantics: the emission is compiled out, and that is the point") {
    // OFF, a widget's annotation call expands to `((void)0)` - no
    // branch, no store, nothing to measure. The observable is that the
    // whole widget surface still exists and still runs: a frame driven
    // with the switch off produces exactly what it produced before T7,
    // and the context still answers its API (off, empty, refusing).
    // The machinery itself is covered by the cases above, which run in
    // this configuration too - only the emission cannot be observed
    // here, which is what the compile flag bought.
    CHECK(WS_UI_SEMANTICS == 0);
    GuiContext gui;
    LayoutCursor layout;
    const ws::ui::gui::ChromeTheme theme = ws::ui::gui::kDefaultChrome;
    static const char kLabel[] = "still-works";
    stub.reset();
    gui.begin_frame(resting());
    (void)layout.begin_panel(Rect{0.0f, 0.0f, 200.0f, 300.0f}, 0.0f);
    (void)ws::ui::gui::button(gui, layout, theme, kLabel, 80.0f);
    layout.end_panel();
    gui.end_frame();
    // The button drew, claims nothing at rest, and the context never
    // allocated its frame table.
    CHECK(!gui.semantics_enabled());
    CHECK(gui.semantics().empty());
    CHECK(gui.semantics().nodes == nullptr);
}

#endif  // WS_UI_SEMANTICS