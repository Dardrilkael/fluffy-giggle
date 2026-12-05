// The hierarchy row: one flat, visible tree node with caller-owned
// selection and expansion. The caller emits rows in preorder and uses each
// branch's open flag to place its descendants; no retained tree or layout
// stack lives here. The behavior/draw/painter split matches the other
// interactive families in src/gui/CLAUDE.md.

#include "widgets_detail.hpp"

#include <algorithm>
#include <cstdint>

namespace ws::ui::gui {

bool tree_node(GuiContext& gui, LayoutCursor& layout,
               const ChromeTheme& theme, const char* label, int depth,
               bool selected, bool* open, float width, bool disabled) {
    const RowLayout row = begin_widget_row(gui, layout, theme, label, width);
    TreeNodeResult result = tree_node_behavior(gui, row.id, row.rect, depth,
                                               selected, open, disabled);
    fold_hover_t(gui, row.id, result, theme);
    // The state: a picked row reports selected, an open branch reports
    // expanded, and a branch that is neither open nor selected is plain.
    [[maybe_unused]] const SemanticState tree_state =
        SemanticState::none |
        (selected ? SemanticState::selected : SemanticState::none) |
        (result.open ? SemanticState::expanded : SemanticState::none);
    WS_GUI_NOTE_SEMANTICS(gui, Role::tree_item, row.id, row.rect, label,
                          tree_state);
    result.selection_t =
        gui.animate_toward(row.id, selected ? 1.0f : 0.0f,
                           motion_duration(theme));
    paint(theme, &WidgetPainters::tree_node, &tree_node_draw, row.rect, result,
          theme, label);
    return result.clicked;
}

TreeNodeResult tree_node_behavior(GuiContext& gui, WidgetId id,
                                  const Rect& rect, int depth, bool selected,
                                  bool* open, bool disabled,
                                  const HitShape& hit_shape) {
    TreeNodeResult result{
        begin_widget_paint(gui, id, rect, disabled, hit_shape)};
    result.depth = std::max(depth, 0);
    result.branch = open != nullptr;
    result.open = open != nullptr && *open;
    result.selected = selected;
    result.clicked = result.hit.clicked || key_activated(gui, id);
    result.toggled = result.clicked && result.branch;
    if (result.toggled) {
        *open = !*open;
        result.open = *open;
    }

    // Horizontal expansion is local to the focused branch. Consume both
    // directions even at a boundary so spatial focus navigation never also
    // handles the same press or OS repeat. Leaves leave both keys alone.
    if (result.focused && result.branch) {
        if (!result.toggled &&
            gui.key_pressed_or_repeated(ws::input::keys::kRight) && !*open) {
            *open = true;
            result.open = true;
            result.toggled = true;
        } else if (!result.toggled &&
                   gui.key_pressed_or_repeated(ws::input::keys::kLeft) &&
                   *open) {
            *open = false;
            result.open = false;
            result.toggled = true;
        }
        gui.consume_key(ws::input::keys::kLeft);
        gui.consume_key(ws::input::keys::kRight);
    }
    return result;
}

void tree_node_draw(const Rect& rect, const TreeNodeResult& result,
                    const ChromeTheme& theme, const char* label) {
    ring_draw(result.focused, rect, theme, theme.control_radius());

    const float dim_by = dim_factor(result.state, theme);
    const float selection_t = result.selection_t < 0.0f
                                  ? (result.selected ? 1.0f : 0.0f)
                                  : result.selection_t;
    if (const auto face = selected_list_face_of(result, selection_t, theme)) {
        const Rect snapped = snap_rect(rect);
        r2d::draw_rounded_quad(snapped.x, snapped.y, snapped.width,
                               snapped.height, theme.control_radius(), *face);
    }

    const float amount = std::min(std::max(selection_t, 0.0f), 1.0f);
    if (amount > 0.0f && rect.width > 0.0f && rect.height > 0.0f) {
        const Rect snapped = snap_rect(rect);
        r2d::draw_quad(snapped.x, snapped.y, 3.0f, snapped.height,
                       fade_alpha(dim(theme.control_on, dim_by), amount));
    }

    const float depth_indent =
        static_cast<float>(result.depth) * theme.control_height * 0.75f;
    const float box = theme.control_height;
    const float inset = std::max(theme.check_inset, theme.control_radius());
    const float marker = std::max(0.0f, box - 2.0f * inset);
    const float marker_x = snap_v(rect.x + depth_indent + inset);
    const float marker_y = snap_v(rect.y + (rect.height - marker) * 0.5f);
    if (result.branch && marker > 0.0f) {
        const std::uint32_t mark_color = result.open
                                             ? dim(theme.control_on, dim_by)
                                             : dim(theme.border, dim_by);
        const r2d::Sprite mark = icon_sprite_of(
            theme, result.open ? Icon::chevron_down : Icon::chevron_right);
        if (mark.page != 0) {
            draw_icon(marker_x, marker_y, marker, mark, mark_color);
        } else {
            r2d::draw_quad(marker_x, marker_y, marker, marker, mark_color);
        }
    }

    // Leaves reserve the same disclosure slot as branches. Fitting starts
    // after indentation, so deep rows truncate instead of spilling left.
    const float gap = theme.spacing;
    const float label_x = rect.x + depth_indent + box + gap;
    char scratch[128];
    const LabelFit fit = fit_text(
        label,
        std::max(0.0f, rect.x + rect.width - label_x - theme.label_inset),
        theme, scratch, sizeof(scratch));
    draw_label(label_x, rect.y, rect.height, fit, dim(theme.text, dim_by),
               theme, result.branch ? theme.font_strong : theme.font);
}

}  // namespace ws::ui::gui
