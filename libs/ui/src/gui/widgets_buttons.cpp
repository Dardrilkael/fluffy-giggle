// ws::ui::gui widget functions, one family per file (src/gui/CLAUDE.md):
// the press-and-choose rows - button, checkbox, radio, toggle_switch.
// Each widget composes its split halves in order: the ladder places the
// row (begin_widget_row), the behavior owns the interaction, the draw
// owns the pixels - the public pair is the same seam a custom look uses.
// Every color and metric rides the ChromeTheme; the shared row idioms
// live in widgets_detail.hpp. P6: the button's variants resolve through
// the theme's tokens, the checkbox's mark rides the built-in icon set,
// and the static paint rects snap to the pixel grid.

#include "widgets_detail.hpp"

#include <ws/core/log.hpp>  // core::warn, the cap's one report

#include <algorithm>
#include <array>
#include <cstdint>

namespace ws::ui::gui {

// The flow row's fixed cell capacity, and its warn-once flag: the
// reserved cells' rects are inline (no vector, no heap), so a row of
// more than cap buttons packs and draws only its first cap - the cap
// warns once per process. Defined here (the owning TU), externed by
// gui.h, re-armed by reset_warn_once - the seam the other overflow
// flags ride.
constexpr int kMaxFlowCells = 64;

namespace detail {
bool flow_overflow_warned = false;
}  // namespace detail

bool button(GuiContext& gui, LayoutCursor& layout, const ChromeTheme& theme,
            const char* label, float width, r2d::Sprite icon, bool disabled,
            ButtonStyle style) {
    const RowLayout row = begin_widget_row(gui, layout, theme, label, width);
    ButtonResult result =
        button_behavior(gui, row.id, row.rect, disabled, {}, style);
    fold_hover_t(gui, row.id, result, theme);  // P4: the face traveler
    // T9: the click-pair clock, folded in the composed widget for the same
    // reason fold_hover_t is - the behavior half is theme-free by contract
    // and the window it needs is a theme metric. Sets
    // result.double_clicked (the WidgetPaint bit the whole set now carries),
    // which the convenience return below does not surface; an app that wants
    // it reads the split API's ButtonResult.
    fold_double_click(gui, row.id, result, theme);
    WS_GUI_NOTE_SEMANTICS(gui, Role::button, row.id, row.rect, label, result);
    paint(theme, &WidgetPainters::button, &button_draw, row.rect,
          result, theme, label, icon);
    return result.activated();
}

int button_row_flow(GuiContext& gui, LayoutCursor& layout,
                    const ChromeTheme& theme, const char* label,
                    const char* const* labels, int count,
                    float min_width, const bool* dead) {
    // The packing pass: how many buttons fit on the FIRST line at the
    // floor width (the row's own geometry decides the line breaks -
    // the flow rule this row exists to keep). Each packed line shares
    // its width equally among its buttons, so a full line has no ragged
    // right edge; the LAST cell on a line never shrinks below the
    // floor (equal split of >= floor*count is >= floor).
    if (labels == nullptr || count <= 0) {
        return -1;
    }
    // The cap is the row's own: its reserved rects are inline, so a
    // wider row packs and draws only its first kMaxFlowCells buttons.
    if (count > kMaxFlowCells) {
        if (!detail::flow_overflow_warned) {
            detail::flow_overflow_warned = true;
            core::warn("ui: gui button flow row clamped at {} cells - a "
                       "wider row's extra buttons draw nothing",
                       kMaxFlowCells);
        }
        count = kMaxFlowCells;
    }
    const float avail = std::max(0.0f, layout.remaining_width());
    const float floor_w = std::max(8.0f, min_width);
    // How many floor-width buttons fit on the FIRST line: the closed form
    // measure.hpp keeps - the largest n whose n floors and n-1 gaps fit
    // inside avail is n <= (avail + spacing) / (floor + spacing), so
    // per_line is that quotient truncated and clamped. Each packed line
    // shares its width equally among its buttons, so a full line has no
    // ragged right edge; the LAST cell on a line never shrinks below the
    // floor (equal split of >= floor*count is >= floor).
    const FlowPlan plan = plan_flow(avail, theme.spacing, floor_w, count);
    const int per_line = plan.per_line;

    // The cells' rects, line by line, BEFORE any button draws: the row
    // must reserve every line up front (same_line rewinds between
    // same-line widgets - placing and drawing in one pass per button
    // would lose the line's height bookkeeping the cursor keeps).
    // Every cell is placed at its own true width and rewound onto the
    // line with same_line(), so the cursor's line bookkeeping and the
    // drawn rects agree exactly.
    std::array<Rect, static_cast<std::size_t>(kMaxFlowCells)> cells{};
    for (int first = 0; first < count; first += per_line) {
        const int on_line = std::min(per_line, count - first);
        // The line's shared cell width: the line's room minus its gaps,
        // divided among its cells (measure.hpp's own arithmetic - a full
        // line and the last partial one alike, never below half the
        // floor).
        const float each = plan.each_on_line(on_line);
        for (int k = 0; k < on_line; ++k) {
            // The first cell of a line OPENS the line; the rest rewind
            // onto it (one spacing right of the previous cell - the
            // same_line contract the tabs ride too).
            cells[static_cast<std::size_t>(first + k)] =
                layout.next(each, theme.control_height);
            if (k + 1 < on_line) {
                layout.same_line();
            }
        }
    }

    // Draw over the reserved cells - one button per non-null label.
    int clicked = -1;
    for (int i = 0; i < count; ++i) {
        if (labels[i] == nullptr) {
            continue;  // the spacer cell: reserved, never drawn
        }
        gui.ids().push(i);
        const Rect& rect = cells[static_cast<std::size_t>(i)];
        const WidgetId id = gui.ids().id(label);
        const bool disabled =
            dead != nullptr && i < count && dead[i];
        ButtonResult result =
            button_behavior(gui, id, rect, disabled, {});
        fold_hover_t(gui, id, result, theme);
        paint(theme, &WidgetPainters::button, &button_draw, rect, result,
              theme, labels[i], r2d::Sprite{});
        if (result.activated()) {
            clicked = i;  // the last activation wins, like a menu walk
        }
        gui.ids().pop();
    }
    return clicked;
}

ButtonResult button_behavior(GuiContext& gui, WidgetId id, const Rect& rect,
                             bool disabled, const HitShape& hit_shape,
                             ButtonStyle style) {
    ButtonResult result{
        begin_widget_paint(gui, id, rect, disabled, hit_shape)};
    // Keyboard activation: Enter or Space fires the focused button, like
    // a click with no pointer involved. Edge-only (the frame the key went
    // down) and only while THIS button holds the focus.
    result.clicked = result.hit.clicked;
    result.key_clicked = key_activated(gui, id);
    result.style = style;  // the look half's variant, the behavior's carry
    return result;
}

// The variant faces (P6), resolved through tokens only: secondary is the
// plain ladder (control_face_of, the P4 blend included), primary walks
// the accent family, ghost draws NO face at rest (a bare-list row) and
// the hover/press faces live, and danger walks the danger family. The
// focused-at-rest ghost takes the plain background - a transparent body
// would flood with the ring behind it, the same exposed-area rule the
// partial bodies follow. nullopt: draw no face at all.
inline std::optional<std::uint32_t> button_face_of(
    const ButtonResult& result, const ChromeTheme& theme) {
    if (result.state == WidgetState::Disabled) {
        return theme.control_disabled;
    }
    switch (result.style) {
        case ButtonStyle::primary: {
            if (result.state == WidgetState::Pressed) {
                return theme.control_pressed;
            }
            if (result.state == WidgetState::Hovered &&
                result.hover_t >= 0.0f) {
                return mix_colors(theme.control_on, theme.accent_hover,
                                  result.hover_t);
            }
            if (result.state == WidgetState::Hovered) {
                return theme.accent_hover;
            }
            return theme.control_on;
        }
        case ButtonStyle::ghost: {
            if (result.state == WidgetState::Pressed) {
                return theme.control_pressed;
            }
            if (result.state == WidgetState::Hovered) {
                // The hover face fades IN on the traveler when one
                // speaks (the bare-list spelling - there is no resting
                // face to blend from).
                if (result.hover_t >= 0.0f) {
                    return fade_alpha(theme.control_hovered, result.hover_t);
                }
                return theme.control_hovered;
            }
            if (result.focused) {
                return theme.control_bg;  // the ring's backing, like the
                                          // ladder's focused-at-rest rule
            }
            return std::nullopt;
        }
        case ButtonStyle::danger: {
            if (result.state == WidgetState::Pressed) {
                return theme.danger_pressed;
            }
            if (result.state == WidgetState::Hovered &&
                result.hover_t >= 0.0f) {
                return mix_colors(theme.danger, theme.danger_hover,
                                  result.hover_t);
            }
            if (result.state == WidgetState::Hovered) {
                return theme.danger_hover;
            }
            return theme.danger;
        }
        case ButtonStyle::secondary:
        default:
            return control_face_of(result, theme);
    }
}

// The variant labels: the accent- and danger-faced buttons wear the
// on-accent label (the contrast pair the theme checks); the rest draw
// `text`.
inline std::uint32_t button_label_of(ButtonStyle style,
                                     const ChromeTheme& theme) {
    return style == ButtonStyle::primary || style == ButtonStyle::danger
               ? theme.text_on_accent
               : theme.text;
}

// The button's look on an ATOM ROW (T6): the same pixels, with the label
// spelled as a row rather than a label. The icon block stays INLINE - its
// min(corner_radius, height*0.5f) / side / used arithmetic is
// button-specific and frozen, and draw_icon's own centering is a different
// shape, so routing it through the walk would be a second spelling. Only
// the LABEL is a row's first atom, which is the byte-identity case T6
// rides: one text atom at its natural width draws exactly what fit_text
// over the same label answered before.
void button_draw_atoms(const Rect& rect, const ButtonResult& result,
                       const ChromeTheme& theme, const AtomRow& row,
                       r2d::Sprite icon) {
    // The focus ring: the on-accent outline behind the face, so Tab
    // navigation is legible. Skipped for degenerate rects - a
    // zero-width face would show the ring with nothing in it.
    ring_draw(result.focused, rect, theme);

    // The disabled look: the dead face for the control, everything else
    // (the icon tint, the label) dimmed through the theme's one helper -
    // 1.0 is the identity for the live states.
    const float dim_by = dim_factor(result.state, theme);

    // The face: the variant ladder (nullopt = the ghost's transparent
    // rest - the row IS the parent chrome until the pointer arrives).
    // The static rect snaps (P6); the ring's expansion stays the
    // behavior rect's own so hit and paint agree at the edges.
    const std::optional<std::uint32_t> face = button_face_of(result, theme);
    const Rect snapped = snap_rect(rect);
    if (face.has_value()) {
        r2d::draw_rounded_quad(snapped.x, snapped.y, snapped.width,
                               snapped.height, theme.corner_radius, *face);
    }

    // The optional icon: a square the control is tall minus the corner
    // insets, so it clears the rounded arcs; white tint keeps the asset's
    // own colors. The sentinel (page 0) draws none. The label bar centers
    // in whatever room the icon leaves.
    float label_x = rect.x;
    float label_room = rect.width;
    if (icon.page != 0) {
        const float inset = std::min(theme.corner_radius, rect.height * 0.5f);
        const float side = rect.height - 2.0f * inset;
        r2d::draw_sprite(snap_v(rect.x + inset), snap_v(rect.y + inset), side,
                         side, dim(r2d::rgba(255, 255, 255), dim_by), icon);
        const float used = rect.height + theme.spacing;
        label_x = rect.x + used;
        label_room = std::max(0.0f, rect.width - used);
    }

    // The row: fitted to the room the icon leaves (minus the face's padding
    // each side), centered - the variant's label color, the draw_label
    // origin snapped. A "##" suffix ids the button but never draws; a
    // too-wide row truncates to "..." on its last text atom inside the face
    // instead of dropping.
    AtomPlacement place;
    place.x = label_x;
    place.box_width = label_room;  // the alignment box
    place.budget =
        std::max(0.0f, label_room - 2.0f * theme.padding);  // what it must FIT
    place.center = true;
    place.row_top = rect.y;
    place.row_height = rect.height;
    place.color = dim(button_label_of(result.style, theme), dim_by);
    // The same 128 every widget hands fit_text (widgets_basic.cpp's
    // kLabelScratchBytes, private to that TU).
    char scratch[128];
    paint_atoms_at(row, place, theme, scratch, sizeof(scratch));
}

void button_draw(const Rect& rect, const ButtonResult& result,
                 const ChromeTheme& theme, const char* label,
                 r2d::Sprite icon) {
    // The label-only spelling (the frozen painter row's own, and what
    // kStockPainters pins): one text atom, no inter-atom spacing. It
    // walks the same paint_atoms_at the row form does, so the stock pixels
    // are the row path's own output rather than a second implementation.
    AtomRow row;
    row.spacing = 0.0f;
    row.push(Atom{AtomKind::text, {}, label, 0.0f});
    button_draw_atoms(rect, result, theme, row, icon);
}

bool checkbox(GuiContext& gui, LayoutCursor& layout, const ChromeTheme& theme,
              const char* label, bool& value, bool disabled) {
    // The row auto-sizes: box, a gap, the label's DISPLAY advance - the
    // font's measure or the fontless per-char estimate, "##" suffixes
    // cut (they id the row, never size it); never clamped, so a label
    // always sizes its own row.
    const float gap = theme.spacing;
    char scratch[128];
    const LabelFit fit =
        fit_text(label, -1.0f, theme, scratch, sizeof(scratch));
    const RowLayout row = begin_widget_row(gui, layout, theme, label,
                                           theme.control_height + gap +
                                               fit.advance);
    CheckboxResult result =
        checkbox_behavior(gui, row.id, row.rect, value, disabled);
    fold_hover_t(gui, row.id, result, theme);  // P4: the face traveler
    result.selected = value;  // T11: one fact, two spellings, one source
    WS_GUI_NOTE_SEMANTICS(gui, Role::check_box, row.id, row.rect, label,
                          result,
                          value ? SemanticState::checked : SemanticState::none);
    paint(theme, &WidgetPainters::checkbox, &checkbox_draw, row.rect,
          result, theme, label, value);
    return result.toggled;
}

CheckboxResult checkbox_behavior(GuiContext& gui, WidgetId id,
                                 const Rect& rect, bool& value,
                                 bool disabled, const HitShape& hit_shape) {
    CheckboxResult result{
        begin_widget_paint(gui, id, rect, disabled, hit_shape)};
    result.toggled = result.hit.clicked || key_activated(gui, id);
    if (result.toggled) {
        value = !value;  // the caller's bool is the state; a click flips it
    }
    return result;
}

void checkbox_draw(const Rect& rect, const CheckboxResult& result,
                   const ChromeTheme& theme, const char* label,
                   bool checked) {
    const float gap = theme.spacing;
    const float box = theme.control_height;

    // The focus ring: behind the BOX - the body the checkbox paints -
    // not the row: the label's half of the row is exposed, and the solid
    // ring draw would flood it with the accent the moment focus lands.
    ring_draw(result.focused, {rect.x, rect.y, box, box}, theme);

    // The disabled look: the dead face for the box, the fill and the
    // label dimmed through the one helper - 1.0 is the identity for the
    // live states.
    const float dim_by = dim_factor(result.state, theme);

    // The box: a control_height square with the same faces a button
    // wears, corners rounded by the theme - the snapped square (P6).
    const std::uint32_t face = control_face_of(result, theme);
    const Rect snapped = snap_rect({rect.x, rect.y, box, box});
    r2d::draw_rounded_quad(snapped.x, snapped.y, snapped.width,
                           snapped.height, theme.corner_radius, face);

    // The check (P6): the accent fill as ever, then the built-in check
    // glyph on top in the on-accent label color - the state reads as a
    // mark, not a solid block, when the theme's font carries the set.
    // The sentinel sprite (fontless, or a skin that answers nothing)
    // degrades to the pre-icon square: today's look, byte for byte.
    const float inset = std::max(theme.check_inset, theme.corner_radius);
    const float fill = box - 2.0f * inset;
    if (checked && fill > 0.0f) {
        r2d::draw_quad(snapped.x + inset, snapped.y + inset, fill, fill,
                       dim(theme.control_on, dim_by));
        const r2d::Sprite mark = icon_sprite_of(theme, Icon::check);
        if (mark.page != 0) {
            const float mark_side =
                std::max(1.0f, fill - theme.label_inset);
            const float mark_x =
                snapped.x + inset + (fill - mark_side) * 0.5f;
            const float mark_y =
                snapped.y + inset + (fill - mark_side) * 0.5f;
            draw_icon(mark_x, mark_y, mark_side, mark,
                      dim(theme.text_on_accent, dim_by));
        }
    }

    // The label beside the box, vertically centered: the theme font's
    // line box, or (fontless) the v1 bar at the fitted advance. The row
    // sized itself to that advance, so no truncation case can fire here
    // - the -1 fit IS the draw's answer.
    char scratch[128];
    const LabelFit fit =
        fit_text(label, -1.0f, theme, scratch, sizeof(scratch));
    draw_label(rect.x + box + gap, rect.y, rect.height, fit,
               dim(theme.text, dim_by), theme);
}

bool radio(GuiContext& gui, LayoutCursor& layout, const ChromeTheme& theme,
           const char* label, int& value, int this_option, bool disabled) {
    // The row auto-sizes like a checkbox's: dot, a gap, the label's
    // DISPLAY advance ("##" suffixes id the row, never size it).
    const float gap = theme.spacing;
    char scratch[128];
    const LabelFit fit =
        fit_text(label, -1.0f, theme, scratch, sizeof(scratch));
    const RowLayout row = begin_widget_row(gui, layout, theme, label,
                                           theme.control_height + gap +
                                               fit.advance);
    RadioResult result =
        radio_behavior(gui, row.id, row.rect, value, this_option, disabled);
    fold_hover_t(gui, row.id, result, theme);  // P4: the face traveler
    result.selected = (value == this_option);  // T11
    WS_GUI_NOTE_SEMANTICS(gui, Role::radio_button, row.id, row.rect, label,
                          result,
                          value == this_option ? SemanticState::checked
                                               : SemanticState::none);
    paint(theme, &WidgetPainters::radio, &radio_draw, row.rect, result,
          theme, label, value == this_option);
    return result.moved;
}

RadioResult radio_behavior(GuiContext& gui, WidgetId id, const Rect& rect,
                           int& value, int this_option, bool disabled,
                           const HitShape& hit_shape) {
    RadioResult result{
        begin_widget_paint(gui, id, rect, disabled, hit_shape)};
    // Selecting the selected option is an idempotent write that reports
    // false: true means the selection MOVED to this option this frame.
    const bool select = result.hit.clicked || key_activated(gui, id);
    const bool was_other = value != this_option;
    if (select) {
        value = this_option;
    }
    result.moved = select && was_other;
    return result;
}

void radio_draw(const Rect& rect, const RadioResult& result,
                const ChromeTheme& theme, const char* label, bool selected) {
    const float gap = theme.spacing;
    const float box = theme.control_height;

    // The focus ring: behind the DOT, asked for at the dot's own
    // half-height so the ring curves with it - the same exposed-label
    // rule the checkbox's box follows.
    ring_draw(result.focused, {rect.x, rect.y, box, box}, theme, box * 0.5f);

    // The disabled look: the dead face for the dot, the fill and the
    // label dimmed through the one helper.
    const float dim_by = dim_factor(result.state, theme);

    // The dot: a control_height circle - the radius asks for half the
    // box, exactly what the draw clamps to - with the faces a button
    // wears; the snapped square (P6).
    const std::uint32_t face = control_face_of(result, theme);
    const Rect snapped = snap_rect({rect.x, rect.y, box, box});
    r2d::draw_rounded_quad(snapped.x, snapped.y, snapped.width,
                           snapped.height, box * 0.5f, face);

    // The selection: an accent circle inset by check_inset alone - the
    // dot is all corner, no straight edge for a fill to poke past, so
    // the checkbox's corner-radius clearance has nothing to clear.
    // Drawn only while this option holds the value, and only when the
    // dot leaves room.
    const float fill = box - 2.0f * theme.check_inset;
    if (selected && fill > 0.0f) {
        r2d::draw_rounded_quad(snapped.x + theme.check_inset,
                               snapped.y + theme.check_inset, fill, fill,
                               fill * 0.5f, dim(theme.control_on, dim_by));
    }

    // The label beside the dot - the same draw a checkbox's label gets.
    char scratch[128];
    const LabelFit fit =
        fit_text(label, -1.0f, theme, scratch, sizeof(scratch));
    draw_label(rect.x + box + gap, rect.y, rect.height, fit,
               dim(theme.text, dim_by), theme);
}

bool toggle_switch(GuiContext& gui, LayoutCursor& layout,
                   const ChromeTheme& theme, const char* label, bool& value,
                   bool disabled) {
    // The row auto-sizes like a checkbox's: the pill (twice the height
    // wide, the height tall), a gap, the label's DISPLAY advance.
    const float gap = theme.spacing;
    const float box = theme.control_height;
    const float track_w = 2.0f * box;
    char scratch[128];
    const LabelFit fit =
        fit_text(label, -1.0f, theme, scratch, sizeof(scratch));
    const RowLayout row =
        begin_widget_row(gui, layout, theme, label, track_w + gap + fit.advance);
    ToggleSwitchResult result =
        toggle_switch_behavior(gui, row.id, row.rect, value, disabled);
    fold_hover_t(gui, row.id, result, theme);  // P4: the face traveler
    // P4: the knob traveler - off's end to on's end under the same id
    // (a distinct side-table type; no collision with the face blend).
    result.travel = gui.animate_toward(row.id, value ? 1.0f : 0.0f,
                                       motion_duration(theme));
    result.selected = value;  // T11
    WS_GUI_NOTE_SEMANTICS(gui, Role::toggle_switch, row.id, row.rect, label,
                          result,
                          value ? SemanticState::checked : SemanticState::none);
    paint(theme, &WidgetPainters::toggle_switch, &toggle_switch_draw,
          row.rect, result, theme, label, value);
    return result.toggled;
}

ToggleSwitchResult toggle_switch_behavior(GuiContext& gui, WidgetId id,
                                          const Rect& rect, bool& value,
                                          bool disabled,
                                          const HitShape& hit_shape) {
    ToggleSwitchResult result{
        begin_widget_paint(gui, id, rect, disabled, hit_shape)};
    result.toggled = result.hit.clicked || key_activated(gui, id);
    if (result.toggled) {
        value = !value;  // the caller's bool is the state; a click flips it
    }
    return result;
}

void toggle_switch_draw(const Rect& rect, const ToggleSwitchResult& result,
                        const ChromeTheme& theme, const char* label,
                        bool on) {
    const float gap = theme.spacing;
    const float box = theme.control_height;
    const float track_w = 2.0f * box;

    // The focus ring: behind the PILL, asked for at the pill's own
    // half-height so the ring curves with its ends - the same
    // exposed-label rule the checkbox's box follows.
    ring_draw(result.focused, {rect.x, rect.y, track_w, box}, theme,
              box * 0.5f);

    // The disabled look: the knob and the label dimmed through the one
    // helper; the track's own dead face is the off state's, while the
    // on state dims its accent (below) like the checkbox's fill.
    const float dim_by = dim_factor(result.state, theme);

    // The pill: the control faces while off; the accent IS the track
    // while on - dimmed under the disabled scope rather than deadened,
    // so the state stays readable. The radius is the pill role (P5): a
    // themed radius_pill, else the track's own half-height - the full
    // pill the stock has always drawn. The static track snaps (P6).
    std::uint32_t face = control_face_of(result, theme);
    if (on) {
        face = dim(theme.control_on, dim_by);
    }
    const Rect snapped = snap_rect({rect.x, rect.y, track_w, box});
    r2d::draw_rounded_quad(snapped.x, snapped.y, snapped.width,
                           snapped.height, pill_or_half(theme, box * 0.5f),
                           face);

    // The knob: a near-white circle (the text color - the bright head
    // reads on both faces) filling the pill's height minus the check
    // inset, traveling between its ends on the result's P4 traveler
    // (snapped when no animation speaks). The KNOB stays unsnapped
    // while it travels (a moving element, the detail header's rule).
    const float knob = box - 2.0f * theme.check_inset;
    if (knob > 0.0f) {
        // P4: the knob travels on the result's traveler - snapped to
        // its end when no animation speaks (-1) or motion is off (the
        // traveler reads exactly 0 or 1 then, and mix_colors is exact
        // at its ends).
        const float at = result.travel >= 0.0f
                             ? result.travel
                             : (on ? 1.0f : 0.0f);
        const float span = track_w - 2.0f * theme.check_inset - knob;
        const float x = rect.x + theme.check_inset + at * span;
        r2d::draw_rounded_quad(x, snapped.y + theme.check_inset, knob, knob,
                               knob * 0.5f, dim(theme.text, dim_by));
    }

    // The label beside the pill - the same draw a checkbox's label gets.
    char scratch[128];
    const LabelFit fit =
        fit_text(label, -1.0f, theme, scratch, sizeof(scratch));
    draw_label(rect.x + track_w + gap, rect.y, rect.height, fit,
               dim(theme.text, dim_by), theme);
}

}  // namespace ws::ui::gui
