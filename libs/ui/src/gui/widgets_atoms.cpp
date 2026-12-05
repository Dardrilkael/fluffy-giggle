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
    float natural[static_cast<std::size_t>(AtomRow::kMaxAtoms)];
    float total = 0.0f;
    int last_text = -1;
    for (int i = 0; i < row.count; ++i) {
        const Atom& atom = row.atoms[static_cast<std::size_t>(i)];
        float extent = 0.0f;
        if (atom.kind == AtomKind::text) {
            extent = measure_text_line(label_display(atom.text), theme);
            last_text = i;  // the HIGHEST text atom wins
        } else {
            extent = atom.width;  // icon and gap carry their own extent
        }
        natural[static_cast<std::size_t>(i)] = extent;
        total += extent;
    }
    if (row.count > 1) {
        total += row.spacing * static_cast<float>(row.count - 1);
    }

    // Shrink only when the row as it stands cannot fit, and only onto the
    // LAST text atom: one ellipsis per row, and at most one atom ever
    // writes the caller's scratch. A row with no text atom (icons and
    // gaps only) never shrinks - there is nothing to ellipsize.
    const bool shrink = total > place.budget && last_text >= 0;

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
            // budget the painter would have handed the label alone.
            const float room =
                shrink && i == last_text
                    ? std::max(0.0f, place.budget -
                                         (total - natural[static_cast<std::size_t>(i)]))
                    : natural[static_cast<std::size_t>(i)];
            const LabelFit fit =
                fit_text(atom.text, room, theme, scratch, scratch_bytes);
            draw_label(cursor, place.row_top, place.row_height, fit,
                       place.color, theme);
            cursor += fit.advance;
        } else if (atom.kind == AtomKind::icon) {
            // A square centered in the row's height - the same vertical
            // rule draw_label's own box rides.
            draw_icon(cursor,
                      place.row_top +
                          (place.row_height - atom.width) * 0.5f,
                      atom.width, icon_sprite_of(theme, atom.icon),
                      place.color);
            cursor += atom.width;
        } else {
            cursor += atom.width;  // a gap draws nothing
        }
        if (i + 1 < row.count) {
            cursor += row.spacing;
        }
    }
}

}  // namespace ws::ui::gui