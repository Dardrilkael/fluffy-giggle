// The T13 focusable-label suite: text()'s opt-in GuiContext overload.
//
// TWO HALVES, tested differently on purpose, exactly the way T7's suite
// splits - because the same asymmetry applies:
//
//   1. EVERY BUILD, COMPILE SWITCH OFF. The BEHAVIOR of the overload -
//      that it registers a focusable, that Tab can land on it, that it is
//      INERT (no hot, no hover, no press, no click), that the opt-in is
//      per CALL rather than per overload (focusable = false is the plain
//      static label), that it is refused under a disabled scope and a
//      modal veil, that the id follows the label's markers, and that the
//      focus draw is what appears only when the row holds the focus. None
//      of that needs the annotation layer compiled in, and all of it is
//      observable through GuiContext's public focus API and the
//      recording r2d stub.
//
//   2. WS_UI_SEMANTICS=1 ONLY (gated at the bottom). The EMISSION: that
//      the focusable spelling publishes one Role::label node, with the
//      caller's own borrowed label pointer, the row's own rect, and the
//      focused bit when it holds. The inert spelling publishes nothing.
//
// What this suite does NOT do is re-test the text() it delegates to: the
// fit, the truncation, the width contract and the pixels are
// test_ui_gui / test_ui_gui_golden's, and the overload's own draw is
// text()'s with at most two draws added under the focus flag.

#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <ws/ui/gui/gui_context.hpp>
#include <ws/ui/gui/id_stack.hpp>
#include <ws/ui/gui/layout_cursor.hpp>
#include <ws/ui/gui/semantics.hpp>
#include <ws/ui/gui/theme.hpp>
#include <ws/ui/gui/widgets.hpp>

#include "gui/gui.h"
#include "ui_gui_stub.hpp"

#include <cstddef>

namespace {

using ws::ui::gui::ChromeTheme;
using ws::ui::gui::GuiContext;
using ws::ui::gui::kDefaultChrome;
using ws::ui::gui::Layer;
using ws::ui::gui::LayoutCursor;
using ws::ui::gui::Rect;
using ws::ui::gui::WidgetId;
using ws::ui::r2d::Font;
using ws::ui::gui_test::stub;
// Glyph is Font's NESTED type, so it gets an alias, not a using-decl -
// the same spelling test_ui_atoms uses.
using Glyph = ws::ui::r2d::Font::Glyph;

// A flat face: every ASCII glyph advances 10 px, line height 20, built
// once outside every counted window (the Font ctor allocates its shared
// out-of-line half). THE THEME UNDER TEST IS FONTED, and it has to be:
// draw_label paints a fonted label through r2d::draw_text and a FONTLESS
// one as a plain quad (widgets_detail.hpp), so a fontless theme would
// make every "one text draw" assertion below count quads instead and
// the label's own record would be silent. test_ui_atoms uses the same
// face for the same reason.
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

// The theme under test: the stock default with the flat face attached,
// whose focus_ring_width is 1 and whose control_bg is the
// focused-bare-row face. Every expectation below that names a colour
// names one of these.
const ChromeTheme& theme() {
    static const ChromeTheme t = [] {
        ChromeTheme c = kDefaultChrome;
        c.font = &flat_font();
        return c;
    }();
    return t;
}

// A pointer nowhere near the panel, so nothing hovers and no press
// builds: a label's behaviour is a resting widget's.
ws::input::InputFrame resting() {
    ws::input::InputFrame frame;
    frame.mouse_x = -1000.0f;
    frame.mouse_y = -1000.0f;
    frame.mouse_present = true;
    return frame;
}

// The pointer over the middle of a row laid out at `row`, with the
// primary button held. `down`/`pressed`/`released` carry the edges.
ws::input::InputFrame over(const Rect& row, bool pressed, bool released,
                           bool down = true) {
    ws::input::InputFrame frame;
    frame.mouse_x = row.x + row.width * 0.5f;
    frame.mouse_y = row.y + row.height * 0.5f;
    frame.mouse_present = true;
    frame.mouse_down[0] = down;
    frame.mouse_pressed[0] = pressed;
    frame.mouse_released[0] = released;
    return frame;
}

// A frame with a key edge set.
ws::input::InputFrame with_key(int key) {
    ws::input::InputFrame frame = resting();
    frame.key_pressed[key] = true;
    return frame;
}

// A fresh cursor inside a panel wide enough for one row and tall enough
// for the cases that walk several. Padding 0 and spacing 0, so the first
// row sits exactly at the panel's origin - the arithmetic a case can
// write down by hand instead of probing for.
struct Harness {
    GuiContext gui;
    LayoutCursor layout;

    Harness() {
        (void)layout.begin_panel(Rect{0.0f, 0.0f, 320.0f, 240.0f}, 0.0f,
                                 0.0f);
    }
    ~Harness() { (void)layout.end_panel(); }
};

// The row a focusable label laid out FIRST in a fresh harness takes:
// control_height tall, at the panel's origin, sized to its own DISPLAY
// advance (a negative width). The advance is fit_text's own answer over
// the same label through the same theme, so the probe and the widget
// cannot disagree about it.
Rect first_row(const char* label) {
    const ChromeTheme& t = theme();
    char scratch[128];
    const ws::ui::gui::LabelFit fit =
        ws::ui::gui::fit_text(label, -1.0f, t, scratch, sizeof(scratch));
    LayoutCursor probe;
    (void)probe.begin_panel(Rect{0.0f, 0.0f, 320.0f, 240.0f}, 0.0f, 0.0f);
    const Rect row = probe.next(fit.advance, t.control_height);
    (void)probe.end_panel();
    return row;
}

// ---------------------------------------------------------------------------
// The frozen signature still stands
// ---------------------------------------------------------------------------

TEST_CASE("labels: the four-argument text() is untouched") {
    // The overload is distinguished by its leading GuiContext&, so the
    // existing spelling compiles and draws exactly what it drew. This
    // case is the regression guard for "add overloads, change nothing".
    stub.reset();
    LayoutCursor layout;
    const ws::ui::gui::ChromeTheme& t = theme();
    static const char kLabel[] = "plain";
    (void)layout.begin_panel(Rect{0.0f, 0.0f, 320.0f, 240.0f}, 0.0f, 0.0f);
    ws::ui::gui::text(layout, t, kLabel);
    (void)layout.end_panel();

    // One text draw, no rounded quads (no ring, no face), no focus claim:
    // the static label stays chrome.
    CHECK(stub.texts == 1);
    CHECK(stub.rounded == 0);
    CHECK(stub.text_log.size() == 1);
    CHECK(stub.text_log[0] == "plain");
}

// ---------------------------------------------------------------------------
// The opt-in is per call, and OFF by default
// ---------------------------------------------------------------------------

TEST_CASE("labels: focusable=false is the plain static label") {
    // Passing the context WITHOUT the flag must not change anything the
    // caller can observe: no registration (Tab cannot land), no node, and
    // text()'s single draw. That is what keeps "opt in" honest for a
    // caller who threads the context through one label in a column and
    // does not want its neighbours Tab-reachable by accident.
    stub.reset();
    Harness h;
    static const char kLabel[] = "bystander";
    const WidgetId id = h.gui.ids().id(kLabel);

    ws::ui::gui::text(h.gui, h.layout, theme(), kLabel, -1.0f, false);
    h.gui.begin_frame(resting());
    h.gui.end_frame();

    CHECK(stub.texts == 1);
    CHECK(stub.rounded == 0);
    // Nothing registered: a Tab frame moves the focus nowhere near this
    // id, because it is not in the table at all.
    h.gui.begin_frame(with_key(ws::input::keys::kTab));
    h.gui.end_frame();
    CHECK(!h.gui.is_focused(id));
    // And the context published nothing: with the layer compiled out
    // there is nothing to check here, and the #if half below checks the
    // converse.
    CHECK(h.gui.semantics().nodes == nullptr);
    CHECK(h.gui.semantics().count == 0);
}

// ---------------------------------------------------------------------------
// The focusable spelling registers, and Tab can land on it
// ---------------------------------------------------------------------------

TEST_CASE("labels: a focusable label enters the Tab order") {
    Harness h;
    static const char kLabel[] = "Name";
    const WidgetId id = h.gui.ids().id(kLabel);

    // Frame 1: the label runs and registers.
    h.gui.begin_frame(resting());
    ws::ui::gui::text(h.gui, h.layout, theme(), kLabel, -1.0f, true);
    h.gui.end_frame();
    // Nothing focused yet - registration only reserves a slot in the
    // walk, it does not take the focus.
    CHECK(!h.gui.is_focused(id));

    // Frame 2: Tab. From nothing, Tab starts at the FIRST registration,
    // and a label with no state() call is still a registration - the
    // tab-only case the focus ladder documents.
    h.gui.begin_frame(with_key(ws::input::keys::kTab));
    ws::ui::gui::text(h.gui, h.layout, theme(), kLabel, -1.0f, true);
    h.gui.end_frame();
    CHECK(h.gui.is_focused(id));
}

TEST_CASE("labels: the focused row draws its ring and its body face") {
    // Only when focused. Unfocused the overload is text()'s one draw -
    // the golden corpus does not move and the allocation gate has
    // nothing new to count. Focused, the row wears the focused-bare-row
    // look: ring_draw's expanded quad BEHIND the row, then the quiet
    // control_bg face that masks its middle, then the label.
    stub.reset();
    Harness h;
    static const char kLabel[] = "Serial";
    const WidgetId id = h.gui.ids().id(kLabel);
    const Rect row = first_row(kLabel);
    const ChromeTheme& t = theme();

    // Frame 1: register, unfocused.
    h.gui.begin_frame(resting());
    ws::ui::gui::text(h.gui, h.layout, theme(), kLabel, -1.0f, true);
    h.gui.end_frame();
    CHECK(stub.texts == 1);
    CHECK(stub.rounded == 0);  // no ring, no face

    // Frame 2: Tab. The move is DEFERRED to end_frame (the rule every
    // deferred mover of the focus rides - nav_next() queues it and
    // end_frame resolves it, "where no widget is running to see it"), so
    // the row in THIS frame still reads unfocused and still draws its
    // single plain label. Asserting the ring here would be asserting
    // against the focus ladder, not against this overload.
    stub.reset();
    h.gui.begin_frame(with_key(ws::input::keys::kTab));
    ws::ui::gui::text(h.gui, h.layout, theme(), kLabel, -1.0f, true);
    h.gui.end_frame();
    CHECK(h.gui.is_focused(id));
    CHECK(stub.rounded == 0);  // the row ran before the focus landed
    CHECK(stub.texts == 1);

    // Frame 3: the row runs again with the focus already held, so it is
    // THIS frame that paints the ring and the face.
    stub.reset();
    const float w = std::max(1.0f, t.focus_ring_width);
    h.gui.begin_frame(resting());
    ws::ui::gui::text(h.gui, h.layout, theme(), kLabel, -1.0f, true);
    h.gui.end_frame();
    CHECK(h.gui.is_focused(id));

    // Two rounded draws, in the order the behind-body trick requires: the
    // ring first (it draws BEHIND), the face second (it masks the ring's
    // middle). The face is the row itself, snapped; the ring is that rect
    // expanded by the theme's own focus ring width on every side.
    // Two rounded draws, in the order the behind-body trick requires: the
    // ring first (it draws BEHIND), the face second (it masks the ring's
    // middle).
    //
    // The row's own rect is READ OFF THE FACE rather than predicted: the
    // face is the row itself, so its recorded rect IS the row, and a
    // probe cursor would have to re-derive the flow the harness has
    // already advanced across three frames (one panel, spacing 0, but
    // the row's y is not 0 by frame 3). Reading it back pins the same
    // contract without duplicating LayoutCursor's arithmetic in the test.
    CHECK(stub.rounded == 2);
    REQUIRE(stub.rounded_log.size() == 2);
    const ws::ui::gui_test::StubDraw ring = stub.rounded_log[0];
    const ws::ui::gui_test::StubDraw face = stub.rounded_log[1];
    CHECK(face.color == t.control_bg);  // the focused bare row's face
    CHECK(face.width == row.width);      // the row's advance-sized width
    CHECK(face.height == t.control_height);
    // The face covers the row, so it masks the ring's middle - which is
    // the whole reason it is drawn at all (see ring_draw's comment). The
    // ring is that same rect expanded by the theme's focus ring width on
    // every side, with the radius grown by it too: it is the solid quad
    // ring_draw puts BEHIND the body.
    CHECK(ring.x == face.x - w);
    CHECK(ring.y == face.y - w);
    CHECK(ring.width == face.width + 2.0f * w);
    CHECK(ring.height == face.height + 2.0f * w);
    CHECK(ring.radius == t.control_radius() + w);
    CHECK(ring.color == t.control_on);  // the ring's own ink
    // And the label still draws once, over both.
    CHECK(stub.texts == 1);
}

TEST_CASE("labels: the focus draw leaves when the focus does") {
    // The draws are gated on is_focused, not on a remembered flag: a
    // label that loses the focus on a later frame stops drawing both.
    Harness h;
    static const char kLabel[] = "email";
    static const char kOther[] = "phone";
    const WidgetId id = h.gui.ids().id(kLabel);
    const WidgetId other = h.gui.ids().id(kOther);

    // Frames 1-3: Tab onto the label (frame 2 queues the deferred move,
    // frame 3 is the frame the row runs focused - the three-frame shape
    // every focus case in this suite and test_ui's own needs).
    h.gui.begin_frame(resting());
    ws::ui::gui::text(h.gui, h.layout, theme(), kLabel, -1.0f, true);
    ws::ui::gui::text(h.gui, h.layout, theme(), kOther, -1.0f, true);
    h.gui.end_frame();
    h.gui.begin_frame(with_key(ws::input::keys::kTab));
    ws::ui::gui::text(h.gui, h.layout, theme(), kLabel, -1.0f, true);
    ws::ui::gui::text(h.gui, h.layout, theme(), kOther, -1.0f, true);
    h.gui.end_frame();
    CHECK(h.gui.is_focused(id));
    h.gui.begin_frame(resting());
    ws::ui::gui::text(h.gui, h.layout, theme(), kLabel, -1.0f, true);
    ws::ui::gui::text(h.gui, h.layout, theme(), kOther, -1.0f, true);
    h.gui.end_frame();
    CHECK(h.gui.is_focused(id));

    // Frame 4: Tab walks on to the second label. With only ONE focusable
    // registered the walk wraps straight back to the same row, so the
    // neighbour exists to give the focus somewhere to go - and the row
    // under test still runs before the deferred move resolves.
    stub.reset();
    h.gui.begin_frame(with_key(ws::input::keys::kTab));
    ws::ui::gui::text(h.gui, h.layout, theme(), kLabel, -1.0f, true);
    ws::ui::gui::text(h.gui, h.layout, theme(), kOther, -1.0f, true);
    h.gui.end_frame();
    CHECK(h.gui.is_focused(other));

    // Frame 5: the row runs with the focus gone. The neighbour is left OUT
    // of this frame on purpose: it holds the focus, and a focused id
    // absent from the current registrations STAYS put (the focus
    // ladder's own rule), so it neither draws a ring that would confuse
    // the count nor drags the focus back. The label under test draws its
    // plain single pass again - a focused label that stops being
    // focused costs nothing extra, exactly as it did at rest.
    stub.reset();
    h.gui.begin_frame(resting());
    ws::ui::gui::text(h.gui, h.layout, theme(), kLabel, -1.0f, true);
    h.gui.end_frame();
    CHECK(!h.gui.is_focused(id));
    CHECK(h.gui.is_focused(other));  // the focus stayed where it landed
    CHECK(stub.rounded == 0);         // no ring, no face - this row's own
    CHECK(stub.texts == 1);
}

// ---------------------------------------------------------------------------
// Focusable AND inert
// ---------------------------------------------------------------------------

TEST_CASE("labels: a focusable label claims nothing the pointer offers") {
    // The whole design is the pair: Tab can land on it (above), and it
    // answers nothing a pointer does. A widget that hit-tested would be a
    // button that looks like prose - egui's sense::focusable_noninteractive
    // is the same pair for the same reason.
    Harness h;
    static const char kLabel[] = "Notes";
    const WidgetId id = h.gui.ids().id(kLabel);
    const Rect row = first_row(kLabel);

    // A press held squarely over the row, then released inside it: the
    // two edges that make every other widget's click.
    ws::input::InputFrame press = over(row, /*pressed=*/true, /*released=*/false);
    h.gui.begin_frame(press);
    ws::ui::gui::text(h.gui, h.layout, theme(), kLabel, -1.0f, true);
    h.gui.end_frame();
    CHECK(!h.gui.is_hot(id));
    CHECK(!h.gui.is_active(id));

    ws::input::InputFrame lift =
        over(row, /*pressed=*/false, /*released=*/true, /*down=*/false);
    h.gui.begin_frame(lift);
    ws::ui::gui::text(h.gui, h.layout, theme(), kLabel, -1.0f, true);
    h.gui.end_frame();
    CHECK(!h.gui.is_hot(id));
    CHECK(!h.gui.is_active(id));
    // It never took the focus either: focus follows the press edge, and
    // a row that never hit-tested got no press edge to follow.
    CHECK(!h.gui.is_focused(id));
}

TEST_CASE("labels: clicking a focused label clears it, like empty space") {
    // The documented press-elsewhere rule, and the reason a label with no
    // state() call is safe: it makes no press claim of its own, so the
    // resting pointer's frame clears the focus exactly as it would over
    // any chrome. This is what stops a focusable label from trapping the
    // keyboard the moment Tab reaches it.
    Harness h;
    static const char kLabel[] = "Region";
    const WidgetId id = h.gui.ids().id(kLabel);
    (void)id;

    // Land the focus...
    h.gui.begin_frame(resting());
    ws::ui::gui::text(h.gui, h.layout, theme(), kLabel, -1.0f, true);
    h.gui.end_frame();
    h.gui.begin_frame(with_key(ws::input::keys::kTab));
    ws::ui::gui::text(h.gui, h.layout, theme(), kLabel, -1.0f, true);
    h.gui.end_frame();
    CHECK(h.gui.is_focused(id));

    // ...then a fresh press ANYWHERE (the label's own row included) and
    // the lift, which is the release the rule keys on.
    const Rect row = first_row(kLabel);
    h.gui.begin_frame(over(row, /*pressed=*/true, /*released=*/false));
    ws::ui::gui::text(h.gui, h.layout, theme(), kLabel, -1.0f, true);
    h.gui.end_frame();
    h.gui.begin_frame(over(row, /*pressed=*/false, /*released=*/true,
                           /*down=*/false));
    ws::ui::gui::text(h.gui, h.layout, theme(), kLabel, -1.0f, true);
    h.gui.end_frame();
    CHECK(!h.gui.is_focused(id));
}

TEST_CASE("labels: no keyboard activation either") {
    // A focusable label is not a control: Enter and Space mean nothing to
    // it. It cannot report anything (the overload returns void), so what
    // this case pins is that the keys are NOT consumed - a host laying a
    // label inside a panel must still see Enter reach its own handler.
    Harness h;
    static const char kLabel[] = "hint";
    const WidgetId id = h.gui.ids().id(kLabel);

    h.gui.begin_frame(resting());
    ws::ui::gui::text(h.gui, h.layout, theme(), kLabel, -1.0f, true);
    h.gui.end_frame();
    h.gui.begin_frame(with_key(ws::input::keys::kTab));
    ws::ui::gui::text(h.gui, h.layout, theme(), kLabel, -1.0f, true);
    h.gui.end_frame();
    CHECK(h.gui.is_focused(id));

    // Enter then Space, one frame each: the row holds the focus through
    // both (nothing moved it) and neither key is spent on it.
    h.gui.begin_frame(with_key(ws::input::keys::kEnter));
    ws::ui::gui::text(h.gui, h.layout, theme(), kLabel, -1.0f, true);
    h.gui.end_frame();
    CHECK(h.gui.is_focused(id));
    h.gui.begin_frame(with_key(ws::input::keys::kSpace));
    ws::ui::gui::text(h.gui, h.layout, theme(), kLabel, -1.0f, true);
    h.gui.end_frame();
    CHECK(h.gui.is_focused(id));
}

// ---------------------------------------------------------------------------
// The refusals
// ---------------------------------------------------------------------------

TEST_CASE("labels: a disabled scope refuses the registration") {
    // register_focusable's own rule, which is correct here too: a locked
    // label is not something a reader should walk into.
    Harness h;
    static const char kLabel[] = "locked";
    const WidgetId id = h.gui.ids().id(kLabel);

    h.gui.begin_frame(resting());
    h.gui.begin_disabled(true);
    ws::ui::gui::text(h.gui, h.layout, theme(), kLabel, -1.0f, true);
    h.gui.end_disabled();
    h.gui.end_frame();

    // Frame 2 keeps the lock around the label: the refusal is a property
    // of the FRAME, not of the first frame that mentioned the widget, so
    // a label that is locked in one frame and not the next is simply not
    // locked in the next. Tab now has an empty table to walk.
    h.gui.begin_frame(with_key(ws::input::keys::kTab));
    h.gui.begin_disabled(true);
    ws::ui::gui::text(h.gui, h.layout, theme(), kLabel, -1.0f, true);
    h.gui.end_disabled();
    h.gui.end_frame();
    CHECK(!h.gui.is_focused(id));
}

TEST_CASE("labels: a modal veil refuses the registration") {
    // Same rule, the other refusal: the veil traps the focus, and a label
    // behind it must not join the walk that escapes the trap. The veil is
    // a layer scope, so the frame raises one, registers a modal-row
    // focusable inside it, and lays the label OUTSIDE it.
    Harness h;
    static const char kLabel[] = "behind";
    const WidgetId id = h.gui.ids().id(kLabel);
    const WidgetId dialog = h.gui.ids().id("dialog");

    // Frame 1: the veil is up, the label lays under it, the dialog is the
    // one thing the veil's own scope registered.
    h.gui.begin_frame(resting());
    h.gui.begin_layer(Layer::modal);
    h.gui.register_focusable(dialog);
    h.gui.end_layer();
    ws::ui::gui::text(h.gui, h.layout, theme(), kLabel, -1.0f, true);
    h.gui.end_frame();

    // Frame 2: Tab. The label never made it into the table, so the walk
    // has only the dialog to reach.
    h.gui.begin_frame(with_key(ws::input::keys::kTab));
    h.gui.begin_layer(Layer::modal);
    h.gui.register_focusable(dialog);
    h.gui.end_layer();
    ws::ui::gui::text(h.gui, h.layout, theme(), kLabel, -1.0f, true);
    h.gui.end_frame();
    CHECK(!h.gui.is_focused(id));
    CHECK(h.gui.is_focused(dialog));
}

// ---------------------------------------------------------------------------
// Identity: the markers work here as everywhere
// ---------------------------------------------------------------------------

TEST_CASE("labels: the id follows the label's markers") {
    // The id comes from IdStack::id, the same call every widget makes, so
    // a "##" hidden suffix and a "###" redirect behave here exactly as
    // they do on a button: the display cuts, the identity holds.
    Harness h;
    static const char kHidden[] = "Port##row-3";
    static const char kRedirect[] = "###fixed";
    const WidgetId hidden_id = h.gui.ids().id(kHidden);
    const WidgetId redirect_id = h.gui.ids().id(kRedirect);

    h.gui.begin_frame(resting());
    ws::ui::gui::text(h.gui, h.layout, theme(), kHidden, -1.0f, true);
    h.gui.end_frame();
    h.gui.begin_frame(with_key(ws::input::keys::kTab));
    ws::ui::gui::text(h.gui, h.layout, theme(), kHidden, -1.0f, true);
    h.gui.end_frame();
    // The first registration takes the first Tab, and it is the id the
    // WHOLE string names - not the visible part.
    CHECK(h.gui.is_focused(hidden_id));

    // The drawn text is the DISPLAY cut: the marker never draws. The
    // stub's last text log answers what actually reached the renderer.
    h.gui.begin_frame(resting());
    ws::ui::gui::text(h.gui, h.layout, theme(), kHidden, -1.0f, true);
    h.gui.end_frame();
    CHECK(stub.text_log.back() == "Port");

    // A "###" label has an empty display: nothing draws, and its row is
    // zero-wide - fit_text's "nothing to say" answer, the same one every
    // label-bearing widget gets. It still registers, under the id the
    // marker NAMES rather than the display it hides - a fresh harness,
    // because this is the only registration the walk can reach.
    stub.reset();
    Harness r;
    r.gui.begin_frame(resting());
    ws::ui::gui::text(r.gui, r.layout, theme(), kRedirect, -1.0f, true);
    r.gui.end_frame();
    CHECK(stub.texts == 0);
    r.gui.begin_frame(with_key(ws::input::keys::kTab));
    ws::ui::gui::text(r.gui, r.layout, theme(), kRedirect, -1.0f, true);
    r.gui.end_frame();
    // Tab's walk reaches it: the registration is under the redirected id,
    // which is the whole point of "###" - the display can change while the
    // identity holds.
    CHECK(r.gui.is_focused(redirect_id));
}

// ---------------------------------------------------------------------------
// HALF 2 - the emission, when the compile switch is ON
// ---------------------------------------------------------------------------

// The anonymous namespace closes HERE, outside the #if: both halves are
// its children, and a close inside the #else leaves the ON build with an
// unclosed namespace (which is exactly the C1075 that costs a build).
}  // namespace

#if WS_UI_SEMANTICS

TEST_CASE("labels: a focusable label publishes one Role::label node") {
    stub.reset();
    Harness h;
    static const char kLabel[] = "Surname";
    const WidgetId id = h.gui.ids().id(kLabel);
    const Rect row = first_row(kLabel);
    h.gui.set_semantics_enabled(true);

    h.gui.begin_frame(resting());
    ws::ui::gui::text(h.gui, h.layout, theme(), kLabel, -1.0f, true);
    h.gui.end_frame();

    const ws::ui::gui::SemanticView view = h.gui.semantics();
    // Exactly one node, and it is a label - the role T7 declared and T13
    // finally publishes.
    std::size_t labels = 0;
    const ws::ui::gui::SemanticNode* node = nullptr;
    for (const ws::ui::gui::SemanticNode& n : view) {
        if (n.role == ws::ui::gui::Role::label) {
            ++labels;
            node = &n;
        }
    }
    CHECK(labels == 1);
    REQUIRE(node != nullptr);
    // The id is the row's own: the same handle the focus ladder uses, so
    // a consumer can drive the widget (or follow the focus) through it.
    CHECK(node->id.value == id.value);
    // The bounds are the composed widget's layout rect - the row the
    // cursor reserved, clipped by nothing, exactly like every other
    // node's.
    CHECK(node->bounds.x == row.x);
    CHECK(node->bounds.y == row.y);
    CHECK(node->bounds.width == row.width);
    CHECK(node->bounds.height == row.height);
    // The label is BORROWED: the caller's own string pointer, marker
    // ampersands and all, because the adapter strips the mnemonic
    // spelling the same way the draw does (the menu_item precedent).
    // A label's display cut is fit_text's business and only affects what
    // is drawn, never what the reader names.
    CHECK(node->label == kLabel);
    // At rest, nothing to say - and no value slot.
    CHECK(node->state == ws::ui::gui::SemanticState::none);
    CHECK(node->value == nullptr);
}

TEST_CASE("labels: the node reports the focus the row holds") {
    // The one state bit a focusable label has. A Tab landing is a
    // DEFERRED move (nav_next queues it, end_frame resolves it, "where no
    // widget is running to see it"), so the frame that pressed Tab
    // publishes a node that is still unfocused - the row ran before the
    // focus arrived. The next frame is the one that annotates the focus,
    // and a reader that polls once a frame sees the transition one frame
    // after the key, exactly as it sees the ring.
    Harness h;
    static const char kLabel[] = "Address";
    h.gui.set_semantics_enabled(true);

    h.gui.begin_frame(resting());
    ws::ui::gui::text(h.gui, h.layout, theme(), kLabel, -1.0f, true);
    h.gui.end_frame();
    h.gui.begin_frame(with_key(ws::input::keys::kTab));
    ws::ui::gui::text(h.gui, h.layout, theme(), kLabel, -1.0f, true);
    h.gui.end_frame();
    REQUIRE(h.gui.is_focused(h.gui.ids().id(kLabel)));

    // Frame 3: the row runs with the focus held.
    h.gui.begin_frame(resting());
    ws::ui::gui::text(h.gui, h.layout, theme(), kLabel, -1.0f, true);
    h.gui.end_frame();

    const ws::ui::gui::SemanticNode* node = nullptr;
    for (const ws::ui::gui::SemanticNode& n : h.gui.semantics()) {
        if (n.role == ws::ui::gui::Role::label) {
            node = &n;
        }
    }
    REQUIRE(node != nullptr);
    CHECK(ws::ui::gui::has(node->state, ws::ui::gui::SemanticState::focused));
}

TEST_CASE("labels: the inert spelling publishes nothing") {
    // The node rides the `focusable` spelling: with it false there is no
    // id to publish, so the opt-in stays all-or-nothing per call.
    Harness h;
    static const char kLabel[] = "bystander";
    h.gui.set_semantics_enabled(true);

    h.gui.begin_frame(resting());
    ws::ui::gui::text(h.gui, h.layout, theme(), kLabel, -1.0f, false);
    h.gui.end_frame();

    std::size_t labels = 0;
    for (const ws::ui::gui::SemanticNode& n : h.gui.semantics()) {
        if (n.role == ws::ui::gui::Role::label) {
            ++labels;
        }
    }
    CHECK(labels == 0);
}

TEST_CASE("labels: the node survives into the next frame's table") {
    // One node per widget call per frame is the caller's contract, and it
    // holds here because the composed call runs once per frame: a second
    // frame republishes ONE node, not two.
    Harness h;
    static const char kLabel[] = "repeat";
    h.gui.set_semantics_enabled(true);

    for (int i = 0; i < 2; ++i) {
        h.gui.begin_frame(resting());
        ws::ui::gui::text(h.gui, h.layout, theme(), kLabel, -1.0f, true);
        h.gui.end_frame();
        std::size_t labels = 0;
        for (const ws::ui::gui::SemanticNode& n : h.gui.semantics()) {
            if (n.role == ws::ui::gui::Role::label) {
                ++labels;
            }
        }
        CHECK(labels == 1);
    }
}

#else  // WS_UI_SEMANTICS

TEST_CASE("labels: the compile switch can be read back as a constant") {
    // The switch is BUILD-WIDE (semantics.hpp): this case pins that a
    // consumer can #if on it the same way the widgets do, so an adapter
    // TU and the widget TU it reads cannot disagree. In this
    // configuration it is OFF, which is why the emission half above
    // compiles out - and why a default build pays literally nothing for
    // the layer, the switch's whole point.
    CHECK(WS_UI_SEMANTICS == 0);
}

#endif  // WS_UI_SEMANTICS