#pragma once

// The atom row: a labeled box as a ROW of things rather than one label.
// A button, a selectable and a tab each spell "fit a label into this
// room and draw it" privately, and a menu item needs that to become
// icon + label + shortcut hint. T6 gives the row ONE spelling and routes
// the three stock painters through it, so the shared path is exercised by
// the existing byte-identity tests instead of sitting dead until the
// menus arrive.
//
// WHAT LIVES WHERE. This header is the public, pure half: the row's
// value type and its measure - no context, no draw, no allocation, the
// same purity class measure.hpp rides (it links that header for the
// measure and theme.hpp for the font). The WALK that paints a row is
// private (src/gui/widgets_atoms.cpp's paint_atoms_at) because it needs
// the private draw_label; the three painters that route through it are
// `<widget>_draw_atoms` in their own family files. A row is never drawn
// by anything but a painter - so this header stays drawable-free and a
// host can size a row without a context.
//
// WHY THE CAPACITY IS FIXED. Eight atoms is 192 bytes of inline storage,
// so a row never allocates and a caller wanting more composes several
// rows rather than growing this one. A row is a value type: build it on
// the stack, pass it by const reference, forget it.

#include <ws/ui/gui/id_stack.hpp>  // label_display, the same cut fit_text makes
#include <ws/ui/gui/icons.hpp>
#include <ws/ui/gui/measure.hpp>  // measure_text_line, the one text measure
#include <ws/ui/gui/theme.hpp>

#include <ws/ui/renderer2d.hpp>

namespace ws::ui::gui {

// One thing in a row.
enum class AtomKind {
    text,  // a label: fit_text fits it, like every other label
    icon,  // a square glyph from the icon set
    gap,   // a fixed run of space
    grow,  // a run of space that takes the row's leftover width
};

// A single atom. `width` is the atom's OWN extent in px for `gap` (a
// fixed gap) and `icon` (the square's side); a `text` atom's extent is
// always its measure, so `width` is ignored there - a text atom is
// measured by the same function every label is (measure_text_line over
// label_display's cut), which is the property that makes a one-text-atom
// row byte-identical to the label it replaced. `grow` reads `width` as a
// MINIMUM: the row's leftover space goes here, and a leftover below the
// minimum (a row already too full) leaves the minimum in place.
//
// `budget` and `color` are the per-atom pair T10 added for the menus'
// item row, and both are OPT-IN: 0.0f means "no personal budget, take the
// row's", 0 means "wear the placement's color". A row without them -
// every stock painter's - reads exactly as it did before, because the
// defaults are inert. They exist because ONE row in the set needs two
// labels with two DIFFERENT rooms and two DIFFERENT colors at once: a
// menu item's label fades like its own state while its shortcut hint
// fades like a hint, and a single row-level budget cannot say both.
// The two knobs are also why a grow row is the row that uses them: a
// grow row never shares its budget, since the grow has already spent it.
struct Atom {
    AtomKind kind = AtomKind::text;
    Icon icon{};                  // AtomKind::icon only
    const char* text = nullptr;   // AtomKind::text only (NUL-terminated;
                                  // label_display cuts it, as fit_text does)
    float width = 0.0f;           // gap / icon: the px extent
                                  // grow: the minimum before leftover
    float budget = 0.0f;          // text: its own shrink budget (0 = row's)
    std::uint32_t color = 0;      // this atom's color (0 = placement's)
};

// A row of atoms laid out left to right. `spacing` is the gap between
// two atoms SHARING the row - a gap atom is an extra slot (a caller
// wanting one gap between two specific atoms pushes one), not the
// inter-atom spacing.
struct AtomRow {
    // Eight atoms fits every row the stock families need today and a
    // host composing icon + label + hint tomorrow. A row wanting more
    // composes several: the cap is a value, not a stretch.
    static constexpr int kMaxAtoms = 8;

    Atom atoms[kMaxAtoms];
    int count = 0;
    float spacing = 0.0f;

    // Appends an atom. OUT OF LINE (src/gui/widgets_atoms.cpp) because it
    // clamps: a ninth push past the cap keeps the first eight and warns
    // ONCE per process through the same seam every other overflow cap
    // rides (gui.h's extern flag, re-armed by reset_warn_once). The row
    // is inline storage, so a dropped atom has nowhere else to go - the
    // alternative is a heap the steady frame cannot pay for.
    void push(const Atom& atom);
};

// The row's natural extent: the sum of the per-atom extents plus the
// inter-atom spacing. Pure - no scratch, no draw, no context, so a host
// sizing a container to a row asks without instantiating anything.
//
// The arithmetic is frozen in the same sense measure.hpp's is: a text
// atom's extent is measure_text_line over label_display's cut, the SAME
// function over the SAME bytes fit_text measures its `whole` with. So a
// row whose extent fits its budget is drawn with the identical bytes the
// label alone would have been, which is what the golden suite pins.
//
// A grow atom contributes its MINIMUM here - the leftover it would take
// is a property of the budget it is drawn into, which this function does
// not know (and must not need to: it is the pure half). So a host sizing
// a container to a row gets the row's floor, and the row drawn into a
// wider box simply spends the extra on the grow.
[[nodiscard]] inline float measure_atoms(const AtomRow& row,
                                         const ChromeTheme& theme) {
    float total = 0.0f;
    for (int i = 0; i < row.count; ++i) {
        const Atom& atom = row.atoms[static_cast<std::size_t>(i)];
        if (atom.kind == AtomKind::text) {
            total += measure_text_line(label_display(atom.text), theme);
        } else {
            total += atom.width;  // icon, gap and grow carry their own
                                  // extent (grow's is its minimum)
        }
    }
    if (row.count > 1) {
        total += row.spacing * static_cast<float>(row.count - 1);
    }
    return total;
}

}  // namespace ws::ui::gui