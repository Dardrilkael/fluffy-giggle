// ws::ui::gui widget functions, one family per file (src/gui/CLAUDE.md):
// the menus' shared ITEM RENDERER. T10 cut this half out of
// widgets_menus.cpp, which was 1130 lines against the ~400-line
// family-file rule and about to grow: the chain keeps the interaction
// (the open chain, the keyboard walk, the hover engine, lay_menu_chain,
// the bar strip and the context popup) and this file keeps the LOOK
// half of the split - one row renderer the chain calls per level, with
// MenuGeometry (the columns the chain laid) and MenuItemPaint /
// MenuTitlePaint (the answers it folded) as the public seam between the
// two. Nothing in here holds state or reads input: a painter row is a
// draw and nothing else.
//
// The label/hint/marker spelling moves onto an AtomRow in the second
// half of T10; the gutter art and the submenu marker stay inline for
// the reasons recorded at each site (a caller-supplied r2d::Sprite is
// not an Icon, and the marker's rotated-quad fallback plus its
// open-dependent color are not one row's single color).

#include "widgets_detail.hpp"

namespace ws::ui::gui {

namespace {

// The mnemonic's underline: a 1px rule under the character's own
// advance, at the line box's bottom - drawn only while the fitted text
// still shows the character (truncation may have eaten it). The width
// measures the char AS DRAWN (its own case), not the uppercased match
// spelling. Private here: the item rows are its only callers, and the
// PARSE it walks (Mnemonic, parse_mnemonic) is the shared half that
// moved up to widgets_detail.hpp for the split.
void draw_mnemonic_underline(float x, float row_top, float row_height,
                             const Mnemonic& m, const LabelFit& fit,
                             std::uint32_t color, const ChromeTheme& theme) {
    if (m.ch == 0 || m.index < 0 || m.text == nullptr ||
        static_cast<std::size_t>(m.index) >= std::strlen(m.text)) {
        return;
    }
    float pre = 0.0f;  // the pen at the mnemonic's byte
    float chw = 0.0f;  // the underlined char's own advance
    const char under = m.text[m.index];
    if (theme.font != nullptr) {
        for (int i = 0; i < m.index; ++i) {
            const r2d::Font::Glyph* g = theme.font->glyph(
                static_cast<unsigned char>(m.text[i]));
            pre += g != nullptr ? g->advance : 0.0f;
        }
        const r2d::Font::Glyph* g =
            theme.font->glyph(static_cast<unsigned char>(under));
        chw = g != nullptr ? g->advance : 0.0f;
    } else {
        pre = static_cast<float>(m.index) * theme.label_char_width;
        chw = theme.label_char_width;
    }
    if (pre >= fit.advance) {
        return;  // truncation ate the character - nothing to underline
    }
    const float line_h =
        theme.font != nullptr ? theme.font->line_height() : row_height * 0.5f;
    r2d::draw_quad(x + pre, label_top(row_top, row_height, theme) + line_h - 1.0f,
                   chw, 1.0f, color);
}

}  // namespace

// --- the split draws (public): the row looks over the chain's answers ---

void menu_item_separator_draw(const Rect& rect, const ChromeTheme& theme) {
    // A rule, not a row: the border face across the middle, the row's
    // full height to breathe. No id, no hit-test, nothing to fire.
    r2d::draw_quad(rect.x, rect.y + rect.height * 0.5f - 1.0f, rect.width,
                   2.0f, theme.border);
}

void menu_item_draw(const Rect& rect, const MenuItemPaint& paint,
                    const ChromeTheme& theme, const MenuItem& item,
                    const MenuGeometry& geometry) {
    // The face: the bare-list look - nothing at all until the highlight
    // or a press marks the row - but the highlight wears the
    // selected-tab accent, and a dead row wears the one dead face
    // wherever it sits.
    if (item.disabled) {
        r2d::draw_quad(rect.x, rect.y, rect.width, rect.height,
                       theme.control_disabled);
    } else if (paint.state == WidgetState::Pressed) {
        r2d::draw_quad(rect.x, rect.y, rect.width, rect.height,
                       theme.control_pressed);
    } else if (paint.highlighted) {
        r2d::draw_quad(rect.x, rect.y, rect.width, rect.height,
                       theme.control_on);
    }
    // The gutter art, centered in a control_height square at the row's
    // left - a button's icon inset, a checkbox's box, a radio's dot:
    // the same shapes the row widgets wear, drawn as the caller's
    // `checked` displays them.
    const float dim_by = dim_factor(paint.state, theme);
    if (geometry.gutter > 0.0f) {
        const float gh = theme.control_height;
        if (item.icon.page != 0) {
            const float inset = std::min(theme.corner_radius, gh * 0.5f);
            const float side = gh - 2.0f * inset;
            if (side > 0.0f) {
                // white: the glyph-tint convention - the sprite shades
                // through its own alpha.
                r2d::draw_sprite(rect.x + inset, rect.y + inset, side, side,
                                 dim(0xFFFFFFFFu, dim_by), item.icon);
            }
        } else if (item.kind == MenuItemKind::check) {
            r2d::draw_rounded_quad(rect.x, rect.y, gh, gh,
                                   theme.corner_radius,
                                   control_face_of(paint, theme));
            if (item.checked) {
                const float inset =
                    std::max(theme.check_inset, theme.corner_radius);
                const float fill = gh - 2.0f * inset;
                if (fill > 0.0f) {
                    r2d::draw_rounded_quad(
                        rect.x + inset, rect.y + inset, fill, fill,
                        theme.corner_radius, dim(theme.control_on, dim_by));
                }
            }
        } else if (item.kind == MenuItemKind::radio) {
            r2d::draw_rounded_quad(rect.x, rect.y, gh, gh, gh * 0.5f,
                                   control_face_of(paint, theme));
            if (item.checked) {
                const float dot = gh - 2.0f * theme.check_inset;
                if (dot > 0.0f) {
                    r2d::draw_rounded_quad(
                        rect.x + theme.check_inset,
                        rect.y + theme.check_inset, dot, dot, dot * 0.5f,
                        dim(theme.control_on, dim_by));
                }
            }
        }
    }
    // The label and the hint, as ONE atom row (T10's row): the label
    // fitted to the room the label column left, the hint fitted to the
    // shortcut column, and a GROW between them so the two columns keep
    // their edges - the label starts at the gutter and the hint ENDS
    // flush against the marker room, wherever either one is truncated.
    //
    // THIS IS THE ROW THAT NEEDS THE GROW, and the reason the two knobs
    // exist. The two labels have two different colors (the label fades
    // like its own state, the hint fades like a hint - the theme's
    // disabled alpha on top), so a single placement color cannot carry
    // them; and a single row-level budget cannot say "the label column
    // is THIS wide and the shortcut column is THAT wide", because one
    // ellipsis on the row's last text atom would cut the hint rather
    // than the label. So each atom carries its own budget and its own
    // color, and the grow - which never shrinks and never ellipsizes -
    // spends whatever the two columns leave over.
    //
    // The row's budget is the content box the columns span, which makes
    // the grow push the hint's right edge exactly where the inline
    // spelling right-aligned it: content_width - marker_room, measured
    // from the label's own start past the gutter.
    char strip[kLabelScratchBytes];
    const Mnemonic m = parse_mnemonic(item.label, strip, sizeof strip);
    const float label_x = rect.x + geometry.gutter;
    const std::uint32_t label_color = dim(theme.text, dim_by);

    // The mnemonic's underline is drawn AFTER the walk, so it needs the
    // label's fitted advance before the row runs - and the label's own
    // fit_text call inside the walk answers identically (fit_text is
    // deterministic), which is why this probe is not a duplicate draw.
    char probe[kLabelScratchBytes];
    const LabelFit label_fit =
        fit_text(m.text, geometry.label_budget, theme, probe, sizeof probe);

    AtomRow row;
    Atom label_atom;
    label_atom.kind = AtomKind::text;
    label_atom.text = m.text;
    label_atom.budget = geometry.label_budget;
    label_atom.color = label_color;
    row.push(label_atom);

    // The GROW sits BETWEEN the label and the hint, not after them: the
    // grow's residual is the budget less the prefix's planned extents
    // less the suffix's, so the label's edge is one side of the spend and
    // the hint's is the other. A trailing grow instead would draw the
    // hint tight against the label and leave the right-aligned column the
    // inline spelling drew un-drawn - a visible drift on every row that
    // has both.
    Atom grow_atom;
    grow_atom.kind = AtomKind::grow;
    grow_atom.width = 0.0f;  // no minimum: the columns own the floor
    row.push(grow_atom);

    // The hint's own budget, and the reason a grow row is the row that
    // can use it: an empty hint is simply not a row atom (the inline
    // spelling skipped the draw too), so a row with no hint is a
    // one-text-atom row whose trailing grow draws nothing at all.
    const bool has_hint =
        item.shortcut != nullptr && item.shortcut[0] != '\0';
    if (has_hint) {
        Atom hint_atom;
        hint_atom.kind = AtomKind::text;
        hint_atom.text = item.shortcut;
        hint_atom.budget = geometry.widest_shortcut;
        hint_atom.color = dim(dim(theme.text, theme.disabled_alpha), dim_by);
        row.push(hint_atom);
    }

    // The placement: the row's box is the content span the columns own,
    // so the grow's residual lands the hint against the marker room.
    AtomPlacement place;
    place.x = label_x;
    place.box_width = std::max(0.0f, geometry.content_width -
                                         geometry.marker_room -
                                         geometry.gutter);
    place.budget = place.box_width;
    place.center = false;
    place.row_top = rect.y;
    place.row_height = rect.height;
    place.color = label_color;

    char row_scratch[kLabelScratchBytes];
    paint_atoms_at(row, place, theme, row_scratch, sizeof row_scratch);

    draw_mnemonic_underline(label_x, rect.y, rect.height, m, label_fit,
                            label_color, theme);
    // The submenu marker (P6): the built-in chevron-right through the
    // icon mapping - the accent while this row's child is open, the
    // faint border while not (the diamond's own colors). A theme
    // without the set keeps the rotated square: the sentinel means
    // "draw the fallback".
    if (item.submenu != nullptr && item.submenu_count > 0) {
        const std::uint32_t mark =
            paint.child_open ? theme.control_on : theme.border;
        const float side = geometry.marker * 0.5f;
        const float cx = rect.x + geometry.content_width -
                         geometry.marker * 0.5f;
        const float cy = rect.y + rect.height * 0.5f;
        const r2d::Sprite mark_sprite = icon_sprite_of(theme,
                                                       Icon::chevron_right);
        if (mark_sprite.page != 0) {
            draw_icon(cx - side * 0.5f, cy - side * 0.5f, side, mark_sprite,
                      dim(mark, dim_by));
        } else {
            r2d::draw_quad(cx - side * 0.5f, cy - side * 0.5f, side, side,
                           dim(mark, dim_by), {}, 0.785398f);
        }
    }
}

void menu_title_draw(const Rect& rect, const MenuTitlePaint& paint,
                     const ChromeTheme& theme, const char* title) {
    // The ring first, behind whatever face follows - the citizenship
    // ladder's spelling every focused row takes.
    ring_draw(paint.focused, rect, theme);
    const float dim_by = dim_factor(paint.state, theme);
    // Face priority: press feedback, then the open title, then hover.
    // An idle title wears NOTHING - text on the bar strip, the VS Code
    // menu look - and the OPEN title wears the popup window's own face
    // (panel_bg), so the title and the menu below it read as one
    // connected surface.
    if (paint.state == WidgetState::Pressed) {
        r2d::draw_rounded_quad(rect.x, rect.y, rect.width, rect.height,
                               theme.corner_radius, theme.control_pressed);
    } else if (paint.open) {
        r2d::draw_rounded_quad(rect.x, rect.y, rect.width, rect.height,
                               theme.corner_radius, theme.panel_bg);
    } else if (paint.state == WidgetState::Hovered) {
        r2d::draw_rounded_quad(rect.x, rect.y, rect.width, rect.height,
                               theme.corner_radius, theme.control_hovered);
    }
    // The label, centered like a tab's, mnemonic underlined.
    char strip[kLabelScratchBytes];
    const Mnemonic m = parse_mnemonic(title, strip, sizeof strip);
    char fit_scratch[kLabelScratchBytes];
    const LabelFit fit =
        fit_text(m.text,
                 // +1px: the strip sizes a title to advance + 2*padding, and
                 // the layout's rounding can leave this budget a hair short
                 // of the advance - which ellipsized "View" to "Vi...".
                 std::max(0.0f, rect.width - 2.0f * theme.padding + 1.0f),
                 theme, fit_scratch, sizeof fit_scratch);
    const float label_x = rect.x + (rect.width - fit.advance) * 0.5f;
    draw_label(label_x, rect.y, rect.height, fit, dim(theme.text, dim_by),
               theme);
    draw_mnemonic_underline(label_x, rect.y, rect.height, m, fit,
                            dim(theme.text, dim_by), theme);
}

}  // namespace ws::ui::gui