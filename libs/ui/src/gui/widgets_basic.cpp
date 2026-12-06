// ws::ui::gui widget functions, one family per file (src/gui/CLAUDE.md):
// the static chrome rows - collapsing_header, selectable, text,
// separator, progress - plus fit_text, the public label measure every
// family file fits its labels through. One definition for the archive:
// it lives here, beside the text widget that shows what it measures.

#include "widgets_detail.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>

namespace ws::ui::gui {
namespace {

// The busy indicators' persistent halves: the wrap-around phase each
// one advances on the frame clock, keyed by the widget's label - the
// one number a running indicator owns. Two structs, not one shared:
// persistent_state keys by type as well as id, and a caller laying a
// spinner and an indeterminate bar under one label would otherwise
// share (and fight over) one phase.
struct SpinnerPhase {
    float phase = 0.0f;  // [0, 1): the turn, one eighth per bright dot
};
struct IndeterminatePhase {
    float phase = 0.0f;  // [0, 1): the sweep, the band's trip across
};

// Capacity of the stack buffer each widget hands fit_text. A label that
// needs more than this truncates, whatever width it was given.
constexpr std::size_t kLabelScratchBytes = 128;

// Hard pixel metrics: literals on purpose (not theme metrics), named here
// so each is stated once and the draw code reads as intent.
constexpr float kSelectionBarWidth = 3.0f;   // selectable's left accent bar
constexpr float kSeparatorThickness = 2.0f;  // separator's rule
constexpr float kFillInset = 1.0f;           // progress fill / band, per side
constexpr float kStatusTextDim = 0.85f;      // status_bar text, vs. body text

// Busy-indicator timing and geometry.
constexpr float kSpinnerPeriodSeconds = 0.8f;  // one full turn
constexpr float kSweepPeriodSeconds = 1.2f;    // one band trip
constexpr int kSpinnerDots = 8;
constexpr float kSpinnerTwoPi = 6.2831853f;
constexpr float kSpinnerHalfPi = 1.5707963f;

// True for a UTF-8 continuation byte (10xxxxxx): never the start of a
// codepoint, so a cut must not land on it.
bool is_utf8_continuation(char c) {
    return (static_cast<unsigned char>(c) & 0xC0u) == 0x80u;
}

// Advance a wrap-around phase on the frame clock. A zero dt (headless),
// a negative one (clock stepped back) or a non-finite one holds the
// phase: a negative phase would index a negative dot / start the band
// off-screen, and NaN would poison the state for good.
float advance_phase(float phase, float dt_seconds, float period_seconds) {
    if (!(dt_seconds > 0.0f) || !std::isfinite(dt_seconds)) {
        return phase;
    }
    return std::fmod(phase + dt_seconds / period_seconds, 1.0f);
}

}  // namespace

// fit_text's body. The display cut first (label_display - "##" id
// suffixes never draw), then the width pass: the whole display when it
// fits, and only a miss truncates - longest fitting prefix + ASCII
// "..." - the cut backed up over UTF-8 continuation bytes so no
// codepoint splits (the fontless theme never draws the text, but the
// answer is a C string any caller could). Both measures ride one
// lambda: the theme font's honest glyph advance, or the per-byte
// estimate the v1 bars size from. The copy lands in the CALLER'S
// scratch - the only buffer fit_text ever writes - and only when
// something changed, so the mid-frame no-allocation rule holds on
// every path.
LabelFit fit_text(const char* label, float max_width,
                  const ChromeTheme& theme, char* scratch,
                  std::size_t scratch_bytes) {
    if (label == nullptr) {
        return {"", 0.0f};  // no label at all: nothing to draw
    }
    const std::string_view display = label_display(label);
    if (display.empty()) {
        return {"", 0.0f};  // nothing to say: nothing to draw
    }

    // A marker cut the display when the label continues past it: the
    // view over the label is not null-terminated at the cut, so the
    // display moves into scratch as draw-ready bytes. No scratch, no
    // cut - and nothing drawable.
    const char* text = label;
    if (label[display.size()] != '\0') {
        if (scratch == nullptr || scratch_bytes < display.size() + 1) {
            return {"", 0.0f};
        }
        std::memcpy(scratch, display.data(), display.size());
        scratch[display.size()] = '\0';
        text = scratch;
    }

    // The advance of the display as it stands: measure.hpp's own
    // measure - the font's glyph advance, or (fontless) the per-byte
    // estimate the v1 bars size from. Both candidates are the caller's
    // own bytes (the label or the scratch), so they measure in place.
    const float whole =
        measure_text_line(std::string_view(text, display.size()), theme);
    if (max_width < 0.0f || whole <= max_width) {
        return {text, whole};  // fits (or nobody asked for a width)
    }

    // Truncation: prefixes longest-first, each composed in scratch as
    // prefix + "..." and measured whole. The whole display already
    // missed, so the longest candidate cuts at least one byte; k = 0
    // is the bare "..." - the last resort, and past it nothing draws.
    if (scratch == nullptr || scratch_bytes < 4) {
        return {"", 0.0f};  // not even the bare "..." could be built
    }
    const std::size_t cap = scratch_bytes - 1;  // room for the terminator
    std::size_t k_max = display.size() - 1;  // cut at least one byte
    if (k_max > cap - 3) {
        k_max = cap - 3;  // the longest prefix that + "..." still fits
    }
    for (std::size_t k = k_max + 1; k-- > 0;) {
        // UTF-8: back up while the byte at the cut continues the
        // codepoint before it - the prefix keeps whole codepoints
        // (corrupt bytes stay corrupt; utf8_next forgives them).
        while (k > 0 && is_utf8_continuation(display[k])) {
            --k;
        }
        std::memcpy(scratch, display.data(), k);
        scratch[k] = '.';
        scratch[k + 1] = '.';
        scratch[k + 2] = '.';
        scratch[k + 3] = '\0';
        const float advance =
            measure_text_line(std::string_view(scratch, k + 3), theme);
        if (advance > 0.0f && advance <= max_width) {
            return {scratch, advance};
        }
        if (k == 0) {
            break;  // the bare "..." was the last candidate
        }
    }
    return {"", 0.0f};  // not even "..." fits: nothing drawable
}

bool collapsing_header(GuiContext& gui, LayoutCursor& layout,
                       const ChromeTheme& theme, const char* label,
                       bool& open, float width, bool disabled) {
    // Fill-width: a header wants its container's line.
    const RowLayout row = begin_widget_row(gui, layout, theme, label, width);
    CollapsingHeaderResult result =
        collapsing_header_behavior(gui, row.id, row.rect, open, disabled);
    fold_hover_t(gui, row.id, result, theme);  // P4: the face traveler
    result.open = open;  // T11
    WS_GUI_NOTE_SEMANTICS(gui, Role::button, row.id, row.rect, label, result,
                          open ? SemanticState::expanded : SemanticState::none);
    paint(theme, &WidgetPainters::collapsing_header,
          &collapsing_header_draw, row.rect, result, theme, label, open);
    // The answer is the state AFTER the flip: the caller's `if` places
    // this frame's children when the click just opened it.
    return open;
}

CollapsingHeaderResult collapsing_header_behavior(
    GuiContext& gui, WidgetId id, const Rect& rect, bool& open,
    bool disabled, const HitShape& hit_shape) {
    CollapsingHeaderResult result{
        begin_widget_paint(gui, id, rect, disabled, hit_shape)};
    result.toggled = result.hit.clicked || key_activated(gui, id);
    if (result.toggled) {
        open = !open;  // the caller's bool is the state; a click flips it
    }
    return result;
}

void collapsing_header_draw(const Rect& rect,
                            const CollapsingHeaderResult& result,
                            const ChromeTheme& theme, const char* label,
                            bool open) {
    // The focus ring: the on-accent as a 1px outline behind the row, so
    // Tab navigation is legible. Skipped for degenerate rows.
    ring_draw(result.focused, rect, theme);

    // The disabled look: the dead face for the row, the marker and the
    // label dimmed through the one helper.
    const float dim_by = dim_factor(result.state, theme);

    // The row: the faces a button wears, using the control-radius role.
    const std::uint32_t face = control_face(result.state, theme);
    const Rect snapped = snap_rect(rect);
    r2d::draw_rounded_quad(snapped.x, snapped.y, snapped.width,
                           snapped.height, theme.control_radius(), face);

    // Center the marker in the row rather than assuming the rect is one
    // control high. The sentinel keeps the pre-icon square fallback.
    const float box = theme.control_height;
    const float inset = std::max(theme.check_inset, theme.control_radius());
    const float marker = box - 2.0f * inset;
    if (marker > 0.0f) {
        const std::uint32_t mark_color =
            open ? dim(theme.control_on, dim_by) : dim(theme.border, dim_by);
        const r2d::Sprite mark = icon_sprite_of(
            theme, open ? Icon::chevron_down : Icon::chevron_right);
        const float marker_y = snap_v(rect.y + (rect.height - marker) * 0.5f);
        if (mark.page != 0) {
            draw_icon(snapped.x + inset, marker_y, marker, mark, mark_color);
        } else {
            r2d::draw_quad(snapped.x + inset, marker_y, marker, marker,
                           mark_color);
        }
    }

    // The label beside the marker, like a checkbox's - LEFT-aligned: a
    // header reads from the left. Fitted to the room the marker leaves
    // (minus a face inset each side).
    const float gap = theme.spacing;
    char scratch[kLabelScratchBytes];
    const LabelFit fit =
        fit_text(label, std::max(0.0f, rect.width - box - gap -
                                          2.0f * theme.label_inset),
                 theme, scratch, sizeof(scratch));
    draw_label(rect.x + box + gap, rect.y, rect.height, fit,
               dim(theme.text, dim_by), theme, theme.font_strong);
}

bool selectable(GuiContext& gui, LayoutCursor& layout,
                const ChromeTheme& theme, const char* label, bool selected,
                float width, bool disabled) {
    // Fill-width: list rows want their container's line.
    const RowLayout row = begin_widget_row(gui, layout, theme, label, width);
    SelectableResult result =
        selectable_behavior(gui, row.id, row.rect, disabled);
    fold_hover_t(gui, row.id, result, theme);  // P4: the face traveler
    result.selection_t =
        gui.animate_toward(row.id, selected ? 1.0f : 0.0f,
                           motion_duration(theme));
    result.selected = selected;  // T11
    // A list row, not a bare button: the row's own label plus whether
    // it is the picked one - the fields a list a11y consumer needs and a
    // pressable button does not carry.
    WS_GUI_NOTE_SEMANTICS(gui, Role::list_item, row.id, row.rect, label,
                          result,
                          selected ? SemanticState::selected
                                   : SemanticState::none);
    paint(theme, &WidgetPainters::selectable, &selectable_draw,
          row.rect, result, theme, label, selected);
    return result.clicked;
}

SelectableResult selectable_behavior(GuiContext& gui, WidgetId id,
                                     const Rect& rect, bool disabled,
                                     const HitShape& hit_shape) {
    SelectableResult result{
        begin_widget_paint(gui, id, rect, disabled, hit_shape)};
    // Keyboard select: Enter or Space reports the focused row, edge-only
    // - a click with no pointer involved. The selection itself stays
    // the caller's to write.
    result.clicked = result.hit.clicked || key_activated(gui, id);
    return result;
}

// The selectable's look on an ATOM ROW (T6): the same pixels, the label
// spelled as a row. One text atom at its natural width walks to exactly
// what fit_text over the same label answered before, which is the
// byte-identity case the golden suite pins.
void selectable_draw_atoms(const Rect& rect, const SelectableResult& result,
                           const ChromeTheme& theme, const AtomRow& row,
                           bool selected) {
    // The focus ring: the on-accent as a 1px outline behind the row.
    // Skipped for degenerate rows.
    ring_draw(result.focused, rect, theme, theme.control_radius());

    const float dim_by = dim_factor(result.state, theme);
    const float selection_t = result.selection_t < 0.0f
                                  ? (selected ? 1.0f : 0.0f)
                                  : result.selection_t;

    // Selection is a quiet full-row face as well as the accent edge;
    // hover, press and disabled still own their stronger live faces.
    if (const auto face = selected_list_face_of(result, selection_t, theme)) {
        const Rect snapped = snap_rect(rect);
        r2d::draw_rounded_quad(snapped.x, snapped.y, snapped.width,
                               snapped.height, theme.control_radius(), *face);
    }

    // The selection edge follows the same traveler, so toggling selection
    // never leaves the face and its accent marker at different strengths.
    const float amount = std::min(std::max(selection_t, 0.0f), 1.0f);
    if (amount > 0.0f && rect.width > 0.0f && rect.height > 0.0f) {
        const Rect snapped = snap_rect(rect);
        r2d::draw_quad(snapped.x, snapped.y, kSelectionBarWidth,
                       snapped.height,
                       fade_alpha(dim(theme.control_on, dim_by), amount));
    }

    // The label, left-aligned past the bar's room (selected and
    // unselected rows align).
    AtomPlacement place;
    place.x = rect.x + theme.check_inset;
    place.box_width = 0.0f;  // left-aligned at x, not centered
    place.budget = std::max(0.0f, rect.width - theme.check_inset -
                                      theme.label_inset);
    place.center = false;
    place.row_top = rect.y;
    place.row_height = rect.height;
    place.color = dim(theme.text, dim_by);
    char scratch[kLabelScratchBytes];
    paint_atoms_at(row, place, theme, scratch, sizeof(scratch));
}

void selectable_draw(const Rect& rect, const SelectableResult& result,
                     const ChromeTheme& theme, const char* label,
                     bool selected) {
    // The label-only spelling (the frozen painter row's own): one text
    // atom, no inter-atom spacing, through the same walk the row form
    // takes - so the stock pixels are the row path's own output.
    AtomRow row;
    row.spacing = 0.0f;
    row.push(Atom{AtomKind::text, {}, label, 0.0f});
    selectable_draw_atoms(rect, result, theme, row, selected);
}

void text(LayoutCursor& layout, const ChromeTheme& theme,
          const char* label, float width) {
    // Chrome: no id, no hit-test, no state - it lays out and draws, and
    // that is all. A caller wanting a faded label dims its own theme
    // copy; the gui does not invent a Disabled state for something that
    // cannot be disabled.
    char scratch[kLabelScratchBytes];
    const LabelFit fit = fit_text(label, width < 0.0f ? -1.0f : width, theme,
                                  scratch, sizeof(scratch));
    // A negative width sizes the row to the label's DISPLAY advance -
    // marker-cut, never truncated, like a checkbox's sizing fit (and a
    // "##" suffix neither ids nor sizes anything here: it just never
    // draws). A fixed width pins the row and truncates the label into
    // it instead. fit_text's own tests own the truncation ladder.
    const Rect rect =
        layout.next(width < 0.0f ? fit.advance : width, theme.control_height);
    draw_label(rect.x, rect.y, rect.height, fit, theme.text, theme);
}

int text_wrapped(LayoutCursor& layout, const ChromeTheme& theme,
                 const char* label, float width) {
    // The truncation-free face of text(): the word wrap. One
    // line-height row per line, each drawing its slice through the same
    // draw_label every body row uses, and the line count handed back to
    // the caller out of the same walk. Breaks land at spaces only; a
    // hard '\n' always breaks; a word wider than the whole width rides
    // its own line whole rather than splitting mid-word - THE rule this
    // widget exists to keep. Fontless: the estimate's arithmetic (per
    // byte, label_char_width) walks the same ladder, so the flow
    // reserves honest room either way.
    if (label == nullptr || *label == '\0') {
        return 0;
    }
    const float max_w = width < 0.0f
                            ? std::max(0.0f, layout.remaining_width())
                            : width;
    const float line_h = theme.font != nullptr &&
                                 theme.font->line_height() > 0.0f
                             ? theme.font->line_height() + 2.0f
                             : theme.control_height;
    // The wrap, greedy: walk to the next WORD (spaces and newlines
    // never stall the walk - a space between words is consumed by the
    // next word's advance), keep the word when the joined run still
    // fits, flush at '\n' or when the next word would overflow. A word
    // that starts a line ALWAYS rides (`scan == line_begin`: a word
    // wider than the whole line stands alone, whole - never split
    // mid-word). That walk now lives in measure.hpp
    // (each_wrapped_line), one spelling for every wrapped label, and its
    // fit test rides measure.hpp's own measure over a VIEW - the
    // label_display cut is a slice of this label, so a word's fit test
    // copies nothing.
    //
    // ONE walk, counting as it draws. The caller reads the line count
    // back AFTER this returns, so there is nothing the count buys that
    // the walk cannot hand over on its way out - and holding the breaks
    // to count them first would mean a vector (one heap block per label
    // per frame), which is exactly the allocation T3 removed. The walk
    // is measure.hpp's (each_wrapped_line) and its fit test rides
    // measure.hpp's own measure over a VIEW - the label_display cut is
    // a slice of this label, so a word's fit test copies nothing.
    const std::string_view rest(label);
    // One line's pixels: its slice copied into the scratch, its row
    // reserved from the flow, its label fitted and drawn through the
    // same draw_label every body row uses.
    const auto emit = [&](std::size_t begin, std::size_t len) {
        char buf[kLabelScratchBytes];
        const std::size_t n = std::min(len, kLabelScratchBytes - 1);
        std::memcpy(buf, rest.data() + begin, n);
        buf[n] = '\0';
        const Rect rect = layout.next(max_w, line_h);
        // draw_label handles both faces: the font's glyphs at the
        // snapped line top, or the fontless bar at the fitted
        // advance (which a fontless theme answers per byte - the
        // same estimate the wrap itself walked, so bar width and
        // reserved row agree).
        const LabelFit fit = fit_text(buf, -1.0f, theme, buf, sizeof(buf));
        draw_label(rect.x, rect.y, rect.height, fit, theme.text, theme);
    };
    // The count and the drawn lines are the one walk: the visitor is
    // called once per line, in draw order, and returns how many.
    return each_wrapped_line(rest, max_w, theme, emit);
}

void heading(LayoutCursor& layout, const ChromeTheme& theme,
             const char* label, float width) {
    // The section break: the strong face at its own baked size, on a
    // row a step taller than a body row. The strong face is the
    // CALLER'S bake (circsim's 18 px semibold against the 16 px body),
    // so the hierarchy is two bakes and one pointer - the theme's
    // documented shape - and the heading just follows whatever size
    // that face carries. fit_text and draw_label read the font off the
    // theme, so the heading rides a swapped COPY (the palette-fade
    // idiom's own move: a local theme variant, never a mutation); a
    // null font_strong falls back to `font`, and fontless the taller
    // bar carries the hierarchy alone.
    const r2d::Font* face =
        theme.font_strong != nullptr ? theme.font_strong : theme.font;
    ChromeTheme strong = theme;
    strong.font = face;
    const float line_h = face != nullptr ? face->line_height()
                                         : theme.control_height * 0.55f;
    const float row_h =
        std::max(theme.control_height + 2.0f, line_h + 10.0f);
    char scratch[kLabelScratchBytes];
    const LabelFit fit = fit_text(label, width < 0.0f ? -1.0f : width, strong,
                                  scratch, sizeof(scratch));
    const Rect rect =
        layout.next(width < 0.0f ? fit.advance : width, row_h);
    draw_label(rect.x, rect.y, rect.height, fit, theme.text, strong);
}

void separator(LayoutCursor& layout, const ChromeTheme& theme, float width) {
    // Fill-width, like button: a negative width means "the rest of the
    // line", resolved against the cursor before the clamp.
    resolve_width(width, layout);
    // A 2-px rule - a hardcoded pixel like the focus ring's 1, not a
    // theme metric. theme.border is the faint line that never competes
    // with content, and the flow's own spacing gives it air on both
    // sides.
    const Rect rect = layout.next(width, kSeparatorThickness);
    r2d::draw_quad(rect.x, rect.y, rect.width, rect.height, theme.border);
}

void progress(LayoutCursor& layout, const ChromeTheme& theme,
              float fraction, float width) {
    // Fill-width, like button: a negative width means "the rest of the
    // line", resolved against the cursor before the clamp.
    resolve_width(width, layout);
    // Clamp to [0, 1], NaN-safe: the inverted comparisons catch a NaN
    // (it fails >= 0) and read it as empty rather than letting it
    // through to the draw.
    if (!(fraction >= 0.0f)) {
        fraction = 0.0f;
    }
    if (!(fraction <= 1.0f)) {
        fraction = 1.0f;
    }
    const Rect rect = layout.next(width, theme.control_height);
    r2d::draw_rounded_quad(rect.x, rect.y, rect.width, rect.height,
                           theme.corner_radius, theme.control_bg);
    // The fill: the accent over the track, rounded with the theme. It
    // insets a hard 1 px (a literal like the focus ring's 1) on every
    // side: the SDF shades a half-pixel antialiasing ramp past the ideal
    // edge, and a fill flush with the track paints that ramp on the
    // track's own outline - the accent reading as escaped. The draw also
    // clamps the radius to the fill's own half-height, so a thin sliver
    // reads as a dot rather than an over-rounded bar.
    const float fill = fraction * rect.width - 2.0f * kFillInset;
    if (fill > 0.0f) {
        r2d::draw_rounded_quad(rect.x + kFillInset, rect.y + kFillInset, fill,
                               rect.height - 2.0f * kFillInset,
                               theme.corner_radius, theme.control_on);
    }
}

void spinner(GuiContext& gui, LayoutCursor& layout, const ChromeTheme& theme,
             const char* label, float size) {
    // The busy indicator: a square of chasing dots that claims nothing
    // and ids only for its phase - `label` never draws (progress's own
    // label discipline: the caller composes the caption beside it).
    // A negative size takes the control height, like every default.
    if (size < 0.0f) {
        size = theme.control_height;
    }
    size = std::max(size, 0.0f);
    const Rect rect = layout.next(size, size);
    const WidgetId id = gui.ids().id(label);
    const SpinnerResult result = spinner_behavior(gui, id);
    // A busy progress bar: `label` never draws (progress's own label
    // discipline - the caller composes the caption beside it) but it IDS
    // the bar, which is exactly what an annotation wants it for. The
    // busy bit is the difference between "40% done" and "working", and a
    // consumer that can only see one bar shape needs it.
    WS_GUI_NOTE_SEMANTICS(gui, Role::progress_bar, id, rect, label,
                          SemanticState::busy);
    paint(theme, &WidgetPainters::spinner, &spinner_draw, rect, result,
          theme);
}

SpinnerResult spinner_behavior(GuiContext& gui, WidgetId id) {
    SpinnerPhase& state = gui.persistent_state<SpinnerPhase>(id);
    // One turn per 0.8 s - the bright dot hands off every tenth of a
    // second, the pace the chase reads at any control size. Headless
    // the frame clock reads 0: the phase holds, the honest answer
    // without time.
    state.phase = advance_phase(state.phase, gui.input().dt_seconds,
                                kSpinnerPeriodSeconds);
    return {state.phase};
}

void spinner_draw(const Rect& rect, const SpinnerResult& result,
                  const ChromeTheme& theme) {
    if (rect.width <= 0.0f || rect.height <= 0.0f) {
        return;  // degenerate: nothing to orbit (the phase still banked)
    }

    // Eight dots on a circle, the bright one wearing the accent and
    // the rest the resting control face. The dot radius keeps a
    // floor (a 1-px dot still reads at tiny sizes), the ring clears
    // it, and a dot draws as a rounded quad at its own half-size - the
    // radius clamp makes each a circle.
    const float center_x = rect.x + rect.width * 0.5f;
    const float center_y = rect.y + rect.height * 0.5f;
    const float dot = std::max(1.0f, rect.width / 16.0f);
    const float ring = std::max(0.0f, rect.width * 0.5f - dot);
    const int bright =
        static_cast<int>(result.phase * static_cast<float>(kSpinnerDots)) %
        kSpinnerDots;
    for (int i = 0; i < kSpinnerDots; ++i) {
        const float angle =
            static_cast<float>(i) *
                (kSpinnerTwoPi / static_cast<float>(kSpinnerDots)) -
            kSpinnerHalfPi;
        const float x = center_x + ring * std::cos(angle);
        const float y = center_y + ring * std::sin(angle);
        r2d::draw_rounded_quad(x - dot, y - dot, 2.0f * dot, 2.0f * dot,
                               dot, i == bright ? theme.control_on
                                                : theme.control_bg);
    }
}

void progress_indeterminate(GuiContext& gui, LayoutCursor& layout,
                            const ChromeTheme& theme, const char* label,
                            float width) {
    // progress's track with nothing to show: a band a third of the
    // track's width sweeps it left to right, wrapping - the busy
    // answer when there is no fraction to draw. `label` ids the bar
    // for its phase and never draws, progress's own label discipline.
    resolve_width(width, layout);
    const Rect rect = layout.next(width, theme.control_height);
    const WidgetId id = gui.ids().id(label);
    const IndeterminateResult result = progress_indeterminate_behavior(gui, id);
    WS_GUI_NOTE_SEMANTICS(gui, Role::progress_bar, id, rect, label,
                          SemanticState::busy);
    paint(theme, &WidgetPainters::progress_indeterminate,
          &progress_indeterminate_draw, rect, result, theme);
}

IndeterminateResult progress_indeterminate_behavior(GuiContext& gui,
                                                    WidgetId id) {
    IndeterminatePhase& state = gui.persistent_state<IndeterminatePhase>(id);
    // One sweep per 1.2 s: fast enough to read as alive, slow enough
    // not to strobe. Headless the band holds.
    state.phase = advance_phase(state.phase, gui.input().dt_seconds,
                                kSweepPeriodSeconds);
    return {state.phase};
}

void progress_indeterminate_draw(const Rect& rect,
                                 const IndeterminateResult& result,
                                 const ChromeTheme& theme) {
    r2d::draw_rounded_quad(rect.x, rect.y, rect.width, rect.height,
                           theme.corner_radius, theme.control_bg);
    if (rect.width <= 2.0f * kFillInset) {
        return;  // no room for a band (headless degenerate included)
    }

    // The band enters off the left edge and exits past the right one,
    // so the visible slice is the intersection with the track - inset
    // the hard 1 px on every side like progress's fill, so the SDF's
    // half-pixel ramp never paints on the track's own outline.
    const float band = rect.width / 3.0f;
    const float span = rect.width + band;  // off-left in to off-right out
    const float pos = -band + result.phase * span;  // the band's left edge
    const float lo = std::max(pos, kFillInset);
    const float hi = std::min(pos + band, rect.width - kFillInset);
    if (hi > lo) {
        r2d::draw_rounded_quad(rect.x + lo, rect.y + kFillInset, hi - lo,
                               rect.height - 2.0f * kFillInset,
                               theme.corner_radius, theme.control_on);
    }
}

Rect status_bar(const ChromeTheme& theme, const char* text) {
    // The frame-anchored strip: full width along the bottom edge, one
    // control height, `text` left-inset past the padding. No row in any
    // flow - no cursor at all - and no id: the caller draws it
    // wherever it fits and keeps its content clear by the returned
    // rect's top edge. Empty frames (headless) answer an empty rect
    // and draw nothing.
    const r2d::FrameSize frame = r2d::frame_size();
    if (frame.width <= 0.0f || frame.height < theme.control_height) {
        return {};
    }
    const Rect rect{0.0f, frame.height - theme.control_height,
                    frame.width, theme.control_height};

    // The chrome: the bar strip's own face (a depth step away from the
    // panels) with a 1-px rule along its top edge - the separator's own
    // look, on the one edge that faces content.
    r2d::draw_quad(rect.x, rect.y, rect.width, rect.height, theme.bar_bg);
    r2d::draw_quad(rect.x, rect.y, rect.width, 1.0f, theme.border);

    // The text, fitted to the width less both insets - a long line
    // truncates like any label. A touch quieter than body text: the
    // status line reports, it does not shout.
    char scratch[kLabelScratchBytes];
    const LabelFit fit =
        fit_text(text, std::max(0.0f, rect.width - 2.0f * theme.padding),
                 theme, scratch, sizeof(scratch));
    draw_label(rect.x + theme.padding, rect.y, rect.height, fit,
               dim(theme.text, kStatusTextDim), theme);
    return rect;
}

}  // namespace ws::ui::gui
