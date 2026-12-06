// ws::ui::gui widget functions, one family per file (src/gui/CLAUDE.md):
// the FOCUSABLE spelling of the static label (T13) - text()'s opt-in
// GuiContext overload.
//
// Why this is its own file and not one more function in widgets_basic.cpp:
// the rule is one widget family per file and never add to a file already
// over ~400 lines, and widgets_basic.cpp is 633. `text` itself stays
// there (frozen - the golden suite pins its pixels) and this file is its
// opt-in twin, which shares the measure, the fit and the draw through the
// same public/private seam every other family file uses.

#include "widgets_detail.hpp"

namespace ws::ui::gui {

// The focusable label (T13). The row, the width contract and the draw are
// text()'s own - same fit, same advance-sized layout, same draw_label -
// so the only thing this overload adds is what the opt-in asks for:
//
//   1. an id, from the label under the current scope, so the registration
//      is stable across frames and a `###` redirect works here exactly as
//      it does everywhere else;
//   2. a focusable registration, so Tab can land on the row - which is
//      the whole point, a screen reader reaching a label the pixel-level
//      set had no way to name;
//   3. a Role::label semantic node, published whenever the layer is
//      compiled in AND enabled, with the caller's own label pointer
//      (borrowed, never copied) and the FOCUSED bit when it holds.
//
// FOCUSABLE AND INERT, and the two halves are the design:
//
//   FOCUSABLE - register_focusable is the public, hit-test-independent
//   registration: it takes the id, appends to the 128-slot table in call
//   order, and refuses under begin_disabled or a modal veil (both
//   silent), and at kInvalidWidgetId or past the cap (both warn once).
//   A registration without state() stays TAB-ONLY - it has no bounds for
//   the spatial walk to use - which is exactly right for a label.
//
//   INERT - this function never calls state(), so the row claims no hot,
//   no hover, no press and no click. It is not a button that looks like
//   prose: egui's sense::focusable_noninteractive is the same pair, and
//   clicking elsewhere (including on the label itself) clears the focus
//   through the ordinary press-elsewhere rule, because a widget that
//   never hit-tests makes no press claim of its own to keep it.
//
// THE DRAW ADDS NOTHING UNLESS FOCUSED. Unfocused, this is text()'s
// single draw_label - byte-identical pixels, which is why the golden
// corpus does not move and the allocation gate has nothing new to count.
// Focused, the row wears the FOCUSED BARE ROW look: the ring_draw
// behind-body trick needs a body that covers the row (the comment on
// ring_draw spells out why - a true stroke would need the body's face to
// repaint its middle), so the row grows the same quiet control_bg face
// `selected_list_face_of` gives a focused unselected list row and masks
// its middle the same way. One face, one ring, two draws, both gated on
// is_focused - so an app with no focusable labels pays nothing at all.
void text(GuiContext& gui, LayoutCursor& layout, const ChromeTheme& theme,
          const char* label, float width, bool focusable) {
    char scratch[kLabelScratchBytes];
    const LabelFit fit = fit_text(label, width < 0.0f ? -1.0f : width, theme,
                                  scratch, sizeof(scratch));
    const Rect rect =
        layout.next(width < 0.0f ? fit.advance : width, theme.control_height);

    // The opt-out spelling is the ordinary static label: no id, no
    // registration, no node. `focusable` defaults to false so a caller
    // passing the context for ONE label in a column does not make its
    // neighbours Tab-reachable by accident.
    if (!focusable) {
        draw_label(rect.x, rect.y, rect.height, fit, theme.text, theme);
        return;
    }

    const WidgetId id = gui.ids().id(label);
    // Registration BEFORE anything reads the focus: a press's claim (not
    // this widget's - it has none) and the deferred movers all resolve
    // against the table the frame builds, and the row must be in it.
    gui.register_focusable(id);
    const bool focused = gui.is_focused(id);
    // The node is the layer's, and it is off (twice over) by default -
    // the macro compiles the push away entirely in a default build. The
    // label is BORROWED: the caller's own string, marker ampersands and
    // all, because the adapter strips the mnemonic spelling the same way
    // the draw does (the menu_item precedent). The DISPLAY cut is
    // fit_text's business and only affects what is drawn, never what the
    // reader names.
    WS_GUI_NOTE_SEMANTICS(
        gui, Role::label, id, rect, label,
        focused ? SemanticState::focused : SemanticState::none);

    // Ring FIRST (it draws behind the body), then the face that masks its
    // middle - the order every citizen widget uses - then the label.
    ring_draw(focused, rect, theme);
    if (focused && rect.width > 0.0f && rect.height > 0.0f) {
        const Rect snapped = snap_rect(rect);
        r2d::draw_rounded_quad(snapped.x, snapped.y, snapped.width,
                               snapped.height, theme.control_radius(),
                               theme.control_bg);
    }
    draw_label(rect.x, rect.y, rect.height, fit, theme.text, theme);
}

}  // namespace ws::ui::gui