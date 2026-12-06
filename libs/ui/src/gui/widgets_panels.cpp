// ws::ui::gui widget functions, one family per file (src/gui/CLAUDE.md):
// the container rows - the tab strip as a pair (tab_behavior/tab_draw,
// one tab's interaction and pixels; tab_bar owns the strip: the id scope
// and the pitch), the begin/end_panel scope every widget lives inside
// (chrome, the clip pair, the id scope and the wheel claim), and
// panel_draw: that chrome alone for a custom container.

#include "widgets_detail.hpp"

#include <ws/core/log.hpp>  // core::warn, the cap's one report

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>

namespace ws::ui::gui {

// The wrap strip's tab cap warn-once flag: defined here (the owning TU),
// externed by gui.h, re-armed by reset_warn_once - the same seam the
// other overflow flags ride.
namespace detail {
bool tab_overflow_warned = false;
}  // namespace detail

namespace {

// The closable strip's tab hit shape: the tab's rect MINUS the round
// close button's circle. The tab and its x are two widgets over one
// rect, and the hit rules give a same-stratum press to whichever
// record order wins (a two-frame click: the later steal) or the first
// claimant (a same-frame tap: the click floor) - mutually exclusive
// answers. Cutting the circle out of the tab's OWN shape settles both
// timings the one way: the x is the only claimant inside the circle,
// the tab the only one outside it, and the x's square corners (inside
// the tab, outside the circle) fall through to the select.
struct TabCloseZone {
    Rect tab;
    Rect close;
};

// The wrap path's fixed capacity. The strip's packing state is inline
// (no vector, no heap): one floor per tab and one line-break bit per
// tab, so a WRAPPING strip is capped here - past it the extra tabs draw
// nothing and the cap warns once per process. The FIXED-pitch path
// needs no packing state at all, so it stays unbounded: a strip wider
// than the cap only loses its tabs when it also asks to wrap.
constexpr int kMaxWrapTabs = 32;

bool tab_hit_outside_close(const void* user, float x, float y) {
    const auto* zone = static_cast<const TabCloseZone*>(user);
    if (!zone->tab.contains(x, y)) {
        return false;
    }
    const float dx = x - zone->close.center_x();
    const float dy = y - zone->close.center_y();
    const float r =
        std::min(zone->close.width, zone->close.height) * 0.5f;
    return dx * dx + dy * dy > r * r;
}

}  // namespace

bool tab_bar(GuiContext& gui, LayoutCursor& layout, const ChromeTheme& theme,
             const char* label, const char* const* tabs, int count,
             int& active, float width, bool disabled, int* closed,
             int* held_tab) {
    // The wrap split: a NEGATIVE width asks the strip to FIT the panel
    // line rather than fixed-pitch it - each tab gets the widest share
    // its own label fits whole into (the no-mid-word-cut rule), and
    // tabs that cannot share the line WRAP onto the next (the strip
    // grows rows, never truncates a label into "..." - the B1
    // contract). A fixed width (>= 0) keeps byte-for-byte the old
    // single-line behavior. The packing: measure each label's floor,
    // greedily fill lines, then hand each line's tabs an equal share
    // of the line with each tab at least its own floor.
    const bool wrap = width < 0.0f;
    float per_tab_w = std::max(width, 0.0f);  // fixed path's pitch
    std::uint32_t opens_line = 0;  // wrap path: bit i set, tab i opens a
                                   // new line (the first is 0)
    if (wrap) {
        // The cap is the wrap path's own: its packing state is inline,
        // so a wider strip's extra tabs cannot be laid out. The FIXED
        // path above needs none of it and stays unbounded - hence the
        // clamp lives inside the branch, not on the strip.
        if (count > kMaxWrapTabs) {
            if (!detail::tab_overflow_warned) {
                detail::tab_overflow_warned = true;
                core::warn("ui: gui tab strip clamped at {} tabs - a "
                           "wrapping strip's extra tabs draw nothing",
                           kMaxWrapTabs);
            }
            count = kMaxWrapTabs;
        }
        float floors[kMaxWrapTabs];  // wrap path only: each tab's floor
        const float avail = std::max(0.0f, layout.remaining_width());
        for (int i = 0; i < count; ++i) {
            const char* tab_label = tabs != nullptr ? tabs[i] : nullptr;
            const std::string_view display =
                label_display(tab_label != nullptr ? tab_label : "");
            // The floor: the label whole (measure.hpp's measure - the
            // font's advance or the fontless per-byte estimate, over the
            // label_display cut in place, no std::string per tab per
            // frame), the face's side air, and (a closable strip) the
            // x's own reserved corner.
            floors[i] = measure_text_line(display, theme) +
                        2.0f * theme.padding +
                        (closed != nullptr ? theme.padding + 12.0f : 0.0f);
        }
        // The packing: measure.hpp's greedy walk over those floors (keep
        // taking tabs while the line's total stays within it; the FIRST
        // tab always rides, so a tab wider than the whole line rides it
        // alone, whole). It answers the per-tab line membership as the
        // opens_line bits the trailing rewind below reads, and the pitch
        // - the widest floor across ALL lines, capped by what a line can
        // hold (one pitch reads as one strip; mixed pitches would look
        // like a broken row).
        const WrapPlan plan = plan_wrap(floors, count, theme.spacing, avail);
        opens_line = plan.opens_line;
        per_tab_w = plan.pitch;
    }
    const float tab_w = std::max(per_tab_w, 0.0f);  // like button: no
                                                    // mirrored quads

    bool changed = false;
    if (closed != nullptr) {
        *closed = -1;  // no tab's x has fired (yet) this frame
    }
    if (held_tab != nullptr) {
        *held_tab = -1;  // no tab's press is held (yet) this frame
    }
    // The strip's own scope: each tab ids by index under it, so duplicate
    // tab labels in one strip stay distinct widgets (the loop-children
    // discipline, without stringifying).
    gui.ids().push(label);
    for (int i = 0; i < count; ++i) {
        // The wrap path's line breaks live in the trailing rewind
        // below: a tab whose index opens a new line lands at the
        // flow's next row (next() does that on its own after the
        // previous line's last tab advanced the cursor and the rewind
        // was skipped); a tab CONTINUING a line rewinds onto it, flush.
        gui.ids().push(i);
        const Rect rect = layout.next(tab_w, theme.control_height);
        // The x's geometry, BEFORE the tab's behavior: the tab's hit
        // shape needs the circle, and the label's fit budget needs the
        // zone. A small round 12-px hitbox at the tab's right edge,
        // padded in by the theme's own inset so it breathes inside the
        // tab instead of touching its border - small on purpose: the
        // tab is the fat target, the x is the precise one.
        const bool closable = closed != nullptr;
        constexpr float kCloseHit = 12.0f;
        const Rect close_rect{
            rect.x + rect.width - theme.padding - kCloseHit,
            rect.y + (rect.height - kCloseHit) * 0.5f, kCloseHit,
            kCloseHit};
        TabCloseZone zone{rect, close_rect};
        HitShape tab_shape;  // the plain rect when not closable
        if (closable) {
            tab_shape.kind = HitShape::Kind::predicate;
            tab_shape.predicate = &tab_hit_outside_close;
            tab_shape.user = &zone;
        }
        // Full citizenship, like a button, per tab - the behavior's fold
        // (registration in strip order so Tab walks the strip left to
        // right, state()'s one hit-test, the Enter/Space edge). The
        // trailing `disabled` parameter is the same lock on the whole
        // strip: registration skipped (Tab walks past), state() handed
        // the lock, and the selection below cannot move (a dead row
        // reports no click, holds no focus for the keys).
        const WidgetId tab_id = gui.ids().id("tab");
        TabResult result = tab_behavior(gui, tab_id, rect, disabled,
                                        tab_shape);
        // The held claim: the press that started inside this tab, kept
        // while it lasts (capture) wherever the pointer carries it -
        // the drag's arm, reported before the paint so a caller can
        // act on the same frame the press lands.
        if (held_tab != nullptr && result.hit.pressed) {
            *held_tab = i;
        }
        fold_hover_t(gui, tab_id, result, theme);  // P4: the face traveler
        // P4: the accent traveler - the selected tab's underline fades
        // in under the tab's own id.
        result.accent_t = gui.animate_toward(tab_id, i == active ? 1.0f : 0.0f,
                                             motion_duration(theme));
        // The closable tab's label, pre-fitted around the x's zone: the
        // painter row fits to the tab minus padding as always, so the
        // reservation must already be spent here - the ellipsized text
        // hands the skin the same shape every tab label arrives in,
        // nothing about the row's signature changes.
        const char* tab_label = tabs != nullptr ? tabs[i] : nullptr;
        char label_scratch[128];
        if (closable && tab_label != nullptr) {
            const float budget = std::max(
                0.0f, rect.width - 2.0f * theme.padding -
                          (theme.padding + kCloseHit));
            const LabelFit fit = fit_text(tab_label, budget, theme,
                                          label_scratch, sizeof(label_scratch));
            tab_label = fit.text;
        }
        WS_GUI_NOTE_SEMANTICS(gui, Role::tab, tab_id, rect, tab_label, result,
                              i == active ? SemanticState::selected
                                          : SemanticState::none);
        result.selected = (i == active);  // T11
        paint(theme, &WidgetPainters::tab, &tab_draw, rect, result, theme,
              tab_label, i == active);
        // A full click or the focused tab's Enter/Space moves the
        // selection; selecting the already-selected tab is a no-op that
        // reports nothing.
        if (result.clicked && i != active) {
            active = i;
            changed = true;
        }
        // The tab's own x: a small round BUTTON, not a blank corner of
        // the tab. The face is the radio's own spelling - a circle in
        // the control face ladder (rest, the hover blend, press, the
        // dead face), so the hitbox is visible as the round target it
        // is before the pointer ever arrives. The mark is the
        // multiplication x drawn as TWO CROSSING STROKES, geometry and
        // not a glyph: the symbol table's own rule (a line-drawn mark
        // reads identically headless, at any zoom, in any font - a
        // glyph needs the face to carry it, and a fontless theme would
        // leave the button an empty circle). Hit-tested as the circle
        // it is drawn as, registered AFTER the tab so painter order
        // and claim order agree.
        if (closable) {
            const WidgetId close_id = gui.ids().id("close");
            HitShape close_hit;
            close_hit.kind = HitShape::Kind::circle;
            ButtonResult close = button_behavior(gui, close_id, close_rect,
                                                 disabled, close_hit,
                                                 ButtonStyle::ghost);
            fold_hover_t(gui, close_id, close, theme);
            // The round face, one draw for every state: control_face_of
            // walks the ladder (the rest face, the P4 hover blend, the
            // press face, the disabled face) the way the checkbox and
            // the radio resolve theirs.
            r2d::draw_rounded_quad(close_rect.x, close_rect.y, kCloseHit,
                                   kCloseHit, kCloseHit * 0.5f,
                                   control_face_of(close, theme));
            // The x mark: two strokes corner to corner of an inset
            // square, muted at rest so the label owns the tab and full
            // ink under the pointer; a dead strip dims through the one
            // helper like every widget's chrome.
            const float cx = close_rect.center_x();
            const float cy = close_rect.center_y();
            constexpr float kArm = kCloseHit * 0.29f;
            constexpr float kMark = 1.6f;
            const bool live = close.state == WidgetState::Hovered ||
                              close.state == WidgetState::Pressed;
            const std::uint32_t ink =
                dim(live ? theme.text : theme.text_muted,
                    dim_factor(close.state, theme));
            r2d::draw_line(cx - kArm, cy - kArm, cx + kArm, cy + kArm, kMark,
                           ink);
            r2d::draw_line(cx - kArm, cy + kArm, cx + kArm, cy - kArm, kMark,
                           ink);
            // The keyboard's legibility: the ring, round like the button
            // it frames (Enter or Space on the focused x closes the tab,
            // exactly like a click).
            ring_draw(close.focused, close_rect, theme, kCloseHit * 0.5f);
            tooltip_text(gui, layout, theme, "close", close_rect,
                         theme_str(theme, Str::close_tab));
            WS_GUI_NOTE_SEMANTICS(gui, Role::button, close_id, close_rect,
                                  theme_str(theme, Str::close_tab), close);
            if (close.activated()) {
                *closed = i;
            }
        }
        gui.ids().pop();
        if (i + 1 < count) {
            // One line, but FLUSH: the strip is one widget's row, not
            // flow items, so the tabs sit at fixed pitch (the strip is
            // count*width wide, the documented geometry) - the explicit
            // 0 gap overrides the panel's item spacing, which would
            // otherwise gap them. The WRAP path breaks the line itself
            // at its packed boundaries (the next tab's own opens_line),
            // so the flush rewind only rides the fixed-pitch strip.
            const bool next_opens_line =
                wrap &&
                ((opens_line >> static_cast<std::uint32_t>(i + 1)) & 1u) != 0u;
            if (!next_opens_line) {
                layout.same_line(0.0f);
            }
        }
    }
    gui.ids().pop();
    return changed;
}

TabResult tab_behavior(GuiContext& gui, WidgetId id, const Rect& rect,
                       bool disabled, const HitShape& hit_shape) {
    TabResult result{begin_widget_paint(gui, id, rect, disabled, hit_shape)};
    // Enter or Space on the focused tab selects it - folded with the
    // click into the one "pick me" signal a tab has.
    result.clicked = result.hit.clicked || key_activated(gui, id);
    return result;
}

// The tab's look on an ATOM ROW (T6): the same pixels, the label spelled
// as a row. One text atom at its natural width draws exactly what fit_text
// over the same label answered before.
void tab_draw_atoms(const Rect& rect, const TabResult& result,
                    const ChromeTheme& theme, const AtomRow& row,
                    bool selected) {
    // The focus ring: the on-accent as a 1px outline behind the tab, so
    // Tab navigation is legible. Skipped for degenerate rows.
    ring_draw(result.focused, rect, theme);

    // The disabled look: the dead face for an idle tab, the selected
    // tab's accent and the label dimmed - the selection stays
    // legible in a dead strip, just faded.
    const float dim_by = dim_factor(result.state, theme);

    // Face priority: the pointer's live states first - press, then
    // hover, EVEN on the selected tab (a one-tab strip's only tab is
    // always selected; a strip that never answers the pointer reads
    // dead) - then the selection's resting face. The selected tab
    // wears the PANEL's face plus the accent underline along its
    // bottom edge - the editor-tab look: it merges with the body it
    // owns instead of floating on the strip. Under the pointer it
    // takes the hover face like any control and KEEPS the underline,
    // so the selection stays legible while the tab answers. An idle
    // unselected tab wears NOTHING: text on the strip, like a menu
    // title at rest. A dead tab claims nothing, so its pressed/hovered
    // branches never fire - and a dead SELECTED tab falls to the
    // selection branch, its dimmed face and underline kept.
    if (result.state == WidgetState::Pressed) {
        r2d::draw_rounded_quad(rect.x, rect.y, rect.width, rect.height,
                               theme.corner_radius,
                               theme.control_pressed);
    } else if (result.state == WidgetState::Hovered && result.hover_t >= 0.0f) {
        // P4: an idle tab wears nothing, so the hover face fades IN
        // (alpha) rather than blending from another face.
        r2d::draw_rounded_quad(rect.x, rect.y, rect.width, rect.height,
                               theme.corner_radius,
                               fade_alpha(theme.control_hovered,
                                          result.hover_t));
    } else if (result.state == WidgetState::Hovered) {
        r2d::draw_rounded_quad(rect.x, rect.y, rect.width, rect.height,
                               theme.corner_radius,
                               theme.control_hovered);
    } else if (selected) {
        r2d::draw_rounded_quad(rect.x, rect.y, rect.width, rect.height,
                               theme.corner_radius,
                               dim(theme.panel_bg, dim_by));
    }
    // The underline: 2 px of accent flush with the bottom edge - the
    // one mark the selection needs once the face stopped shouting.
    // dim_by keeps a dead strip's selection faded. Drawn on every face
    // the selected tab wears, hover and press included: the selection
    // never blinks out from under the pointer.
    if (selected) {
        // P4: the underline fades in on the accent traveler (full
        // strength when no animation speaks).
        const float at =
            result.accent_t >= 0.0f ? result.accent_t : 1.0f;
        r2d::draw_quad(rect.x, rect.y + rect.height - 2.0f, rect.width,
                       2.0f, fade_alpha(dim(theme.control_on, dim_by), at));
    }

    // The tab's label, centered like a button's: fitted to the tab
    // minus its padding. An unselected tab's label wears the MUTED rung
    // - its own gray (#858585 on the dark stock), not an alpha dim of
    // body text - so the selection reads at a glance, not glyph by
    // glyph, and the inactive strip never competes with the panel it
    // fronts. Tab labels never id (the strip ids by
    // INDEX), so a "##" in a tab label is pure display sugar: it
    // cuts and keys nothing.
    const std::uint32_t label_color =
        selected ? theme.text : theme.text_muted;
    AtomPlacement place;
    place.x = rect.x;
    place.box_width = rect.width;  // centered in the tab
    place.budget = std::max(0.0f, rect.width - 2.0f * theme.padding);
    place.center = true;
    place.row_top = rect.y;
    place.row_height = rect.height;
    place.color = dim(label_color, dim_by);
    char scratch[128];
    paint_atoms_at(row, place, theme, scratch, sizeof(scratch));
}

void tab_draw(const Rect& rect, const TabResult& result,
              const ChromeTheme& theme, const char* label, bool selected) {
    // The label-only spelling (the frozen painter row's own): one text
    // atom, no inter-atom spacing, through the same walk the row form
    // takes - so the stock pixels are the row path's own output.
    AtomRow row;
    row.spacing = 0.0f;
    row.push(Atom{AtomKind::text, {}, label, 0.0f});
    tab_draw_atoms(rect, result, theme, row, selected);
}

Rect begin_panel(GuiContext& gui, LayoutCursor& layout,
                 const ChromeTheme& theme, const char* label,
                 const Rect& bounds) {
    // Chrome first, BEFORE the clip push, so the frame and face never clip
    // against the content rect they contain (see panel_chrome) - through
    // the painter seam, so a skin's panel row restyles every surface.
    paint(theme, &WidgetPainters::panel, &panel_draw, bounds, theme);
    // The panel itself is a region: its label is the region's name, and it
    // carries no state bits (a panel holds no value, is not disabled as a
    // whole - a disabled scope inside dims its own children). The node is
    // the region's bounds, NOT the content rect: a consumer that wants what
    // is reachable intersects with the hit clip itself.
    WS_GUI_NOTE_SEMANTICS(gui, Role::panel, kInvalidWidgetId, bounds, label,
                          SemanticState::none);

    // Then the four pushes: the layout panel (it computes the content
    // rect), the clip at that rect and its hit-testing twin (children
    // cannot draw OR claim outside - what the clip hides cannot win the
    // pointer either), and the id scope (children id under the panel). A
    // degenerate content rect - an overflowed panel or bounds smaller
    // than the padding - pushes an empty clip: honestly nothing, rather
    // than children leaking outside.
    const Rect content = layout.begin_panel(bounds, theme.padding,
                                            theme.spacing);
    // A panel is a wheel claimant too - ALL panels are, scrollable or
    // not: the popup that covers a scroll panel eats the wheel even
    // though it scrolls nothing. Keyless: it claims, never consumes.
    gui.register_wheel_claim(bounds, nullptr);
    r2d::push_clip(content.x, content.y, content.width, content.height);
    gui.push_hit_clip(content);
    gui.ids().push(label);
    return content;
}

void end_panel(GuiContext& gui, LayoutCursor& layout) {
    // Exactly the reverse of begin_panel; each pop is a no-op against a
    // push that dropped (headless) or overflowed (the balanced clamps).
    gui.ids().pop();
    r2d::pop_clip();
    gui.pop_hit_clip();
    layout.end_panel();
}

void panel_draw(const Rect& bounds, const ChromeTheme& theme) {
    // The one-line public spelling of the private chrome begin_panel
    // paints before it pushes anything - the same draw both call. The
    // stock function itself never routes (a skin's panel row replaces
    // it whole); the composed callers route TO it.
    panel_chrome(bounds, theme);
}

}  // namespace ws::ui::gui
