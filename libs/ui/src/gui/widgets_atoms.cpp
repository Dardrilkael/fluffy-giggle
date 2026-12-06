// ws::ui::gui widget functions, one family per file (src/gui/CLAUDE.md):
// the atom row's out-of-line halves (T6). Two things live here and neither
// is a widget: AtomRow::push (which clamps at the cap and reports it once)
// and paint_atoms_at - the one walk every family's `*_draw_atoms` entry
// point ends at. It needs the private draw_label, so it cannot be a header
// function; the public atoms.hpp holds the row's value type and its measure,
// which stay pure.

#include "widgets_detail.hpp"

#include <ws/core/log.hpp>  // core::warn, the cap's one report

#include <cstddef>

namespace ws::ui::gui {

// The row's capacity overflow, reported once per process: defined here
// (the owning TU), externed by gui.h, re-armed by reset_warn_once - the
// same seam the flow and tab caps ride. A row is inline storage, so a
// ninth atom has nowhere to go; the first eight are kept and the drop is
// named rather than silently changing what a caller built.
namespace detail {
bool atom_overflow_warned = false;
}  // namespace detail

void AtomRow::push(const Atom& atom) {
    if (count >= kMaxAtoms) {
        if (!detail::atom_overflow_warned) {
            detail::atom_overflow_warned = true;
            core::warn("ui: gui atom row clamped at {} atoms - a wider "
                       "row's extra atoms draw nothing",
                       kMaxAtoms);
        }
        return;  // the row keeps what it already holds
    }
    atoms[static_cast<std::size_t>(count)] = atom;
    ++count;
}

void paint_atoms_at(const AtomRow& row, const AtomPlacement& place,
                    const ChromeTheme& theme, char* scratch,
                    std::size_t scratch_bytes) {
    if (row.count <= 0) {
        return;  // an empty row is nothing to draw
    }

    // --- pass 0: MEASURE -----------------------------------------------------
    // No draw and (unless the row shrinks) no fit call: the natural extent
    // of every atom, the row's total, and which atom is the shrink target.
    // The measures are the SAME function over the SAME bytes fit_text
    // measures a label's `whole` with - that equality is what makes a
    // one-text-atom row byte-identical to the label it replaced.
    //
    // A grow atom (T10) is found here and changes the whole shape of the
    // walk: it carries no natural extent of its own beyond its minimum,
    // it spends the row's leftover, and - the part that matters - a row
    // containing one NEVER applies the row-level shrink. The reason is
    // the row it was added for: a menu item's label and its shortcut
    // hint each carry their OWN budget (the columns lay_menu_chain
    // sized), and letting the hint be the row's shrink target would
    // ellipsize the row's most important tail and leave the label's
    // column intact, which is backwards. So the grow row fits each text
    // atom against its own budget and calls it a day.
    //
    // TWO measure arrays, because the grow needs both views of a text
    // atom. `natural` is the atom's whole measure (what a no-budget atom
    // asks for, and the row's floor). `planned` is what the atom will
    // actually DRAW - the same number, or the fitted advance when the
    // atom carries its own budget and that budget cut it. Only a grow
    // row fills `planned` with fitted numbers (one advance-only call per
    // text atom, the same trick the shrink path uses), because only a
    // grow row reads a SUFFIX's planned extent to size itself: the
    // residual is the budget minus what the prefix already drew minus
    // what the suffix still needs, and "needs" has to be the fitted
    // width a truncated hint really occupies, or the grow would leave
    // the row short of its right edge by exactly the truncation.
    float natural[static_cast<std::size_t>(AtomRow::kMaxAtoms)];
    float planned[static_cast<std::size_t>(AtomRow::kMaxAtoms)];
    float total = 0.0f;
    int last_text = -1;
    int grow_at = -1;
    for (int i = 0; i < row.count; ++i) {
        const Atom& atom = row.atoms[static_cast<std::size_t>(i)];
        if (atom.kind == AtomKind::text) {
            const float whole =
                measure_text_line(label_display(atom.text), theme);
            natural[static_cast<std::size_t>(i)] = whole;
            planned[static_cast<std::size_t>(i)] = whole;
            // One fitted advance, for the grow's suffix arithmetic only.
            // fit_text is deterministic, so pass 1's own call for this
            // same atom answers the same advance and paints the same
            // bytes - this call exists purely so the grow can size.
            if (atom.budget > 0.0f) {
                planned[static_cast<std::size_t>(i)] =
                    fit_text(atom.text, atom.budget, theme, scratch,
                             scratch_bytes)
                        .advance;
            }
            last_text = i;  // the HIGHEST text atom wins
            total += whole;
        } else {
            natural[static_cast<std::size_t>(i)] = atom.width;
            planned[static_cast<std::size_t>(i)] = atom.width;
            if (atom.kind == AtomKind::grow && grow_at < 0) {
                grow_at = i;  // the FIRST grow wins; a second is inert space
            }
            total += atom.width;  // icon, gap and grow carry their own
                                  // extent (grow's is its minimum)
        }
    }
    if (row.count > 1) {
        total += row.spacing * static_cast<float>(row.count - 1);
    }

    // Shrink only when the row as it stands cannot fit, and only onto the
    // LAST text atom: one ellipsis per row, and at most one atom ever
    // writes the caller's scratch. A row with no text atom (icons and
    // gaps only) never shrinks - there is nothing to ellipsize. A grow
    // row never shrinks at all, per the note above.
    const bool shrink = grow_at < 0 && total > place.budget && last_text >= 0;

    // The row's drawn extent - the total with the shrink target's advance
    // substituted, which is what the alignment centers on.
    float extent = total;
    if (shrink) {
        const float room = std::max(
            0.0f, place.budget - (total - natural[static_cast<std::size_t>(
                                                  last_text)]));
        // ONE call, and only its ADVANCE is kept: the pass-1 call answers
        // identically (fit_text is deterministic) and its bytes are what
        // actually draw.
        extent = total - natural[static_cast<std::size_t>(last_text)] +
                 fit_text(row.atoms[static_cast<std::size_t>(last_text)].text,
                          room, theme, scratch, scratch_bytes)
                     .advance;
    }

    // With a grow present the row's extent is the BUDGET whenever the
    // row fits, because the grow spends the leftover: a left-aligned
    // row pushes its tail to the box's right edge and a centered one
    // stays put (the grow takes all the slack, so the prefix keeps its
    // centred place). Only an OVER-full grow row keeps its floor - the
    // row is then wider than its budget and the tail sits past the
    // edge, which is the one spelling "too narrow" can take without
    // ellipsizing a label that asked for no shrink of its own.
    if (grow_at >= 0) {
        extent = std::max(total, place.budget);
    }

    // The grow atom's drawn width, resolved once: the budget less the
    // PREFIX's planned extents less the SUFFIX's planned extents (the
    // inter-atom spacing on both sides accounted), floored at the atom's
    // own minimum. Computed here rather than at the walk's cursor so a
    // SECOND grow (inert, by the first-wins rule above) still leaves
    // the first one's number alone.
    float grow_width = 0.0f;
    if (grow_at >= 0) {
        float prefix = place.center ? (place.box_width - extent) * 0.5f : 0.0f;
        for (int i = 0; i < grow_at; ++i) {
            prefix += planned[static_cast<std::size_t>(i)];
        }
        prefix += row.spacing * static_cast<float>(grow_at);
        float suffix = 0.0f;
        for (int i = grow_at + 1; i < row.count; ++i) {
            suffix += planned[static_cast<std::size_t>(i)];
        }
        suffix += row.spacing *
                  static_cast<float>(row.count - 1 - grow_at);
        grow_width = std::max(row.atoms[static_cast<std::size_t>(grow_at)].width,
                              place.budget - prefix - suffix);
    }

    // --- pass 1: PAINT -------------------------------------------------------
    // Left to right from the alignment's start. Each text atom is fitted at
    // its own room and consumed by draw_label IMMEDIATELY - before the next
    // atom can touch the scratch - so one shared buffer serves the row.
    float cursor = place.x;
    if (place.center) {
        cursor += (place.box_width - extent) * 0.5f;
    }
    for (int i = 0; i < row.count; ++i) {
        const Atom& atom = row.atoms[static_cast<std::size_t>(i)];
        if (atom.kind == AtomKind::text) {
            // A non-shrinking atom asks for exactly its natural width, so
            // fit_text answers {text, whole} with the caller's own bytes;
            // the shrink target asks for its residual room, which is the
            // budget the painter would have handed the label alone. An
            // atom carrying its own budget asks for THAT instead - the
            // per-atom room a grow row is the row that needs, since it
            // never takes the row-level residual.
            float room = natural[static_cast<std::size_t>(i)];
            if (shrink && i == last_text) {
                room = std::max(
                    0.0f, place.budget -
                              (total - natural[static_cast<std::size_t>(i)]));
            } else if (atom.budget > 0.0f) {
                room = atom.budget;
            }
            const LabelFit fit =
                fit_text(atom.text, room, theme, scratch, scratch_bytes);
            draw_label(cursor, place.row_top, place.row_height, fit,
                       atom.color != 0 ? atom.color : place.color, theme);
            cursor += fit.advance;
        } else if (atom.kind == AtomKind::icon) {
            // A square centered in the row's height - the same vertical
            // rule draw_label's own box rides.
            draw_icon(cursor,
                      place.row_top +
                          (place.row_height - atom.width) * 0.5f,
                      atom.width, icon_sprite_of(theme, atom.icon),
                      atom.color != 0 ? atom.color : place.color);
            cursor += atom.width;
        } else if (atom.kind == AtomKind::grow) {
            cursor += i == grow_at ? grow_width : atom.width;
        } else {
            cursor += atom.width;  // a gap draws nothing
        }
        if (i + 1 < row.count) {
            cursor += row.spacing;
        }
    }
}

}  // namespace ws::ui::gui