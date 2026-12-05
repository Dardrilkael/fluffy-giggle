#pragma once

// The debug overlay: what the gui's hit-testing actually DID this frame,
// drawn over the top of everything so a developer can see it while the
// app runs. It exists for the questions the widget set cannot answer by
// looking at it - "why did the wrong row click", "where is my pointer
// actually landing", "what did the clip eat", "which widget has focus" -
// and it is the answer the dead "debug overlay" menu item in the
// playground was already asking for (it toggled a bool nothing read).
//
// TWO HALVES, and the split is deliberate:
//
//   * The RING (GuiContext::debug_ring) records what hit_test did, one
//     entry per widget hit-test per frame, and is OFF by default behind
//     set_debug_recording. Off, the recording path is one branch that
//     is never taken and the context owns no table at all - the same
//     lazy-storage rule semantics.hpp rides, because the same rule
//     applies: a table a normal app never looks at must not cost it.
//     The ring is a fixed-capacity table that never allocates mid-run
//     (it is bought once, at the first enable), so turning it on does
//     not turn the frame into a load-bearing allocator.
//
//   * The DRAW (draw_debug_overlay) paints the recorded frame. It runs
//     only when the host calls it, which is what keeps a shipping app
//     at zero: no recording, no draw call, nothing on screen.
//
// WHAT IS RECORDED, and why from hit_test rather than from the widgets:
// hit_test is the ONE path every widget in the set takes, so recording
// there covers every widget (and any custom widget a host composes) with
// one call site, instead of forty opt-ins that drift the moment someone
// adds a widget and forgets. The entry carries the rect the claims ran
// against - the padded bounds intersected with the innermost hit clip,
// which is the question an overlay is usually asked - plus the three
// live states a ring on the screen can show: hot, active, focused.
//
// WHAT IS NOT RECORDED: a widget inside a disabled scope never reaches
// hit_test (state() short-circuits before it, deliberately - the M10
// rule that a locked widget claims nothing), so it never enters the ring
// and the overlay cannot draw it. That is correct rather than
// incomplete: the overlay shows what the pointer can reach, and a
// disabled row is not that. The hit-clip and focus rects, which are not
// per-widget, are drawn from GuiContext's live accessors instead.
//
// NOTE ON IDENTITY: the ring holds no label and no pointer to widget
// state - only an id, a rect and three bools - so a consumer can keep
// it, print it, or compare frames without a lifetime contract. Matching
// an id back to a name is the host's business (it knows the labels it
// passed).
//
// Like semantics.hpp this header is a VALUE-TYPES header: it does not
// include gui_context.hpp (GuiContext is forward-declared for the one
// draw function that takes it, so gui_context.hpp can include THIS one
// for the ring types without a cycle).

#include <ws/ui/gui/id_stack.hpp>  // WidgetId, kInvalidWidgetId
#include <ws/ui/gui/rect.hpp>

#include <ws/ui/gui/theme.hpp>  // ChromeTheme for the draw entry point

#include <array>
#include <cstdint>

namespace ws::ui::gui {

class GuiContext;  // draw_debug_overlay takes it; the ring types do not

// One recorded hit-test: the id the census saw, the rect its claims ran
// against, and the live states the frame settled it into. A value type
// with no pointer of its own, so the ring is inline storage and the
// overlay walks it without touching anything else.
struct DebugRingEntry {
    WidgetId id = kInvalidWidgetId;
    Rect rect{};       // the claimable rect: the padded bounds
                       // intersected with the innermost hit clip. This
                       // is what the pointer could actually reach, so a
                       // widget clipped away shows the sliver it owns.
                       // One thing to know walking it: the intersection
                       // is a plain max/min, NOT a clamp, so a row
                       // scrolled entirely clear of its viewport lands
                       // here with a NEGATIVE height - the arithmetic form
                       // of "these do not overlap" that every claim tests
                       // and the draw guards on. Test the area, not one
                       // axis, to ask whether a row is reachable.
    bool hot = false;  // LIVE hot claim this frame (the settled hover is
                       // one frame behind by design; the overlay wants
                       // the live one, which is what the pointer is over
                       // right now)
    bool active = false;  // owns a press this frame, fresh or carried
    bool focused = false;  // the keyboard's hot is on this widget
};

// The ring's capacity. Fixed like every gui table (the hit census, the
// focusables, the semantic nodes): a cap that degrades loudly - one warn
// per process plus an `overflowed` bit on the ring - rather than
// allocating mid-frame. 512 is the census's number, and it is
// comfortably past the widget count of any frame the gui has ever laid:
// a gallery page with a few dozen controls, an editor grid, a
// virtualized table that hit-tests only its visible rows.
inline constexpr int kMaxDebugRingEntries = 512;

// The ring itself: the entries, how many this frame recorded, and
// whether a push was dropped. Held behind ONE lazy allocation (see the
// header comment), which is why this is a named type rather than bare
// members on GuiContext: a null there means "never recorded".
struct DebugRing {
    std::array<DebugRingEntry, static_cast<std::size_t>(kMaxDebugRingEntries)>
        entries{};
    int count = 0;
    bool overflowed = false;
};

// A read-only window over a frame's ring, handed out by
// GuiContext::debug_ring(). Same shape as semantics.hpp's SemanticView,
// for the same reason: the consumer is a host (or a test) that wants to
// walk a flat table in one loop, and an empty window is a null pointer
// and a zero count - never a dangling one.
struct DebugRingView {
    const DebugRingEntry* entries = nullptr;
    int count = 0;

    [[nodiscard]] const DebugRingEntry* begin() const { return entries; }
    [[nodiscard]] const DebugRingEntry* end() const {
        return entries + (count > 0 ? count : 0);
    }
    [[nodiscard]] bool empty() const { return count <= 0; }
    [[nodiscard]] const DebugRingEntry& operator[](int index) const {
        return entries[static_cast<std::size_t>(index)];
    }
};

// Paints the frame's ring, plus the two non-per-widget facts an overlay
// is usually asked for: the focus rect (GuiContext::focused_bounds, the
// scroll-into-view seam) and the innermost live hit clip
// (GuiContext::current_hit_clip, the clip that just decided what the
// pointer could reach).
//
// Draws at Layer::toast - above base, popup, tooltip and modal alike -
// through gui.begin_layer/end_layer, so it participates in the one layer
// concept instead of sorting itself by hand, and a modal cannot cover
// it. Recording off (the default) still draws the focus and clip facts,
// which cost the host nothing to ask for; a context with neither draws
// nothing at all.
//
// It draws EDGES only - four ribbons through r2d::draw_line, with no
// face colour, because an overlay paints over the screen it annotates
// and must not mask it - and no text: formatting an id would allocate,
// and the theme's font may be null. The colours are the theme's own
// faces (control_pressed for an active claim, accent_hover for hot,
// control_on for focused), so an overlay follows a skin instead of
// inventing a palette of its own.
void draw_debug_overlay(GuiContext& gui, const ChromeTheme& theme);

}  // namespace ws::ui::gui