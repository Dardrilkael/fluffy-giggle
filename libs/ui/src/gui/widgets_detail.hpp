#pragma once

// The private layer shared by every widget family file (see
// src/gui/CLAUDE.md): the per-widget persistent state structs and the
// row idioms each citizen widget walks, lifted whole from the old
// gui_widgets.cpp anonymous namespace. Internal to the gui src/ tree -
// never under include/ - and inline, so the one spelling links from
// every family TU.

#include <ws/ui/gui/atoms.hpp>
#include <ws/ui/gui/measure.hpp>
#include <ws/ui/gui/painters.hpp>
#include <ws/ui/gui/semantics.hpp>
#include <ws/ui/gui/strings.hpp>
#include <ws/ui/gui/widgets.hpp>

#include <ws/ui/renderer2d.hpp>

#include <algorithm>
#include <array>
#include <cctype>   // std::toupper - the mnemonic's match spelling
#include <cmath>  // std::fabs - the pair's pixel window
#include <cstdint>
#include <cstring>
#include <optional>
#include <type_traits>
#include <utility>

namespace ws::ui::gui {

// --- the painter routing fold ------------------------------------------------
// The one indirection every composed widget walks (P3's seam): the
// theme's row when a skin installed a table AND filled that row, the
// stock draw otherwise. A null table and a null row are the same
// answer - the stock look - so partial skins are legal and the stock
// path stays a predictable never-taken branch. The static assertion
// pins the pair: `stock` must name exactly the function type its row
// holds, so the two spellings cannot drift apart at a call site.
template <typename Row, typename Stock, typename... Args>
inline void paint(const ChromeTheme& theme, Row WidgetPainters::*row,
                  Stock stock, Args&&... args) {
    static_assert(std::is_same_v<Row, Stock>,
                  "the painter row and the stock draw must agree");
    const WidgetPainters* table = theme.painters;
    if (table != nullptr && (table->*row) != nullptr) {
        (table->*row)(std::forward<Args>(args)...);
    } else {
        stock(std::forward<Args>(args)...);
    }
}

// --- P4's motion spelling ----------------------------------------------------
// The duration a traveler runs: the theme's one knob, gated by its own
// switch - 0 (INSTANT) whenever animation is off, so every traveler
// below collapses to the exact pre-P4 value by construction.
inline float motion_duration(const ChromeTheme& theme) {
    return theme.anim_enabled ? theme.anim_duration : 0.0f;
}

// Capacity of the stack buffer each widget hands fit_text. A label that
// needs more than this truncates, whatever width it was given. It lives
// here rather than in widgets_basic.cpp's anonymous namespace because
// the constant is the SHARED contract of every family file that fits a
// label: one spelling, so a second file cannot quietly pick a smaller
// buffer and truncate where its neighbour did not.
constexpr std::size_t kLabelScratchBytes = 128;

// Where a label's line box starts vertically: the font's line height
// centered on the row (draw_text's y is the box top, not a baseline), or
// (fontless) half the row - the bar centering the bar branch does inline.
inline float label_top(float row_top, float row_height,
                       const ChromeTheme& theme) {
    const float h = theme.font != nullptr ? theme.font->line_height()
                                          : row_height * 0.5f;
    return row_top + (row_height - h) * 0.5f;
}

// A scroll region's persistent state and drag table (ScrollState,
// ScrollDragTrack, ScrollDragState) live in the public widgets.hpp now -
// the split scroll halves take them by reference, so a custom scrollable
// region holds its own in the side table.

// drag_float's persistent half (the same side-table discipline): the grab
// in flight - which pointer holds the press, where it started, and the
// value it started from. The anchor is what makes the drag RELATIVE:
// every frame maps the pointer's travel from the press, so no per-frame
// delta bookkeeping exists and a frame skipped mid-drag resumes exactly
// where the finger is.
struct DragState {
    ws::input::PointerId pointer = ws::input::kNoPointer;  // the grabbing pointer, while held
    float anchor_x = 0.0f;      // the grab's pointer x
    float anchor_value = 0.0f;  // the value at the grab
};

// The text field's persistent pair (TextInputState), the typing filter
// (is_insertable) and the per-frame edit lens (EditBuffer) live in the
// public widgets.hpp now - the field's split halves take the state by
// reference and speak the lens's verbs, so a custom text field holds
// its own and edits through the same moves.

// The contact's track: its own slot, or a free one for a fresh press.
// Null only when the table is somehow full, which the sweep in
// begin_scroll_panel makes unreachable (free slots always cover the
// untracked contacts: live contacts are capped at the track count).
inline ScrollDragTrack* drag_track_for(ScrollDragState& drag, ws::input::PointerId id) {
    for (ScrollDragTrack& track : drag.tracks) {
        if (track.id == id) {
            return &track;
        }
    }
    for (ScrollDragTrack& track : drag.tracks) {
        if (track.id == ws::input::kNoPointer) {
            return &track;
        }
    }
    return nullptr;
}

// The rect a themed shadow needs around `bounds` (P5): the window grown
// by the blur on every side and the vertical drop below, or the bounds
// themselves when the theme's shadow tokens are zero - the one spelling
// every overlay scope opens its clip escape on, so a shadow paints past
// the window rect and a shadowless theme clips exactly as before.
inline Rect shadow_bounds(const Rect& bounds, const ChromeTheme& theme) {
    const float blur = theme.shadow_blur;
    if (blur <= 0.0f) {
        return bounds;
    }
    const float drop = std::max(0.0f, theme.shadow_offset_y);
    return {bounds.x - blur, bounds.y - blur, bounds.width + 2.0f * blur,
            bounds.height + 2.0f * blur + drop};
}

// The panel chrome begin_panel and begin_scroll_panel share: the border
// as a rounded outline (P5) - the outer rounded quad in the border face,
// the inner one inset by border_width in the panel face - at the theme's
// PANEL radius. A sub-pixel radius renders the same squares the old
// straight-quad pair did (draw_rounded_quad's own clamp), so one spelling
// covers square and rounded skins alike. Degenerate panels clamp their
// face to nothing instead of drawing backwards.
inline void panel_chrome(const Rect& bounds, const ChromeTheme& theme) {
    r2d::draw_rounded_outline(bounds.x, bounds.y, bounds.width, bounds.height,
                              theme.panel_radius(),
                              std::max(1.0f, theme.border_width),
                              theme.border, theme.panel_bg);
}

// The overlay panel scope every stratum-raised window shares - the
// popup scope, the modal's panel half, and the menu windows: AFTER the
// caller pushes its layer (and the modal paints its veil), this pushes
// the clip ESCAPE at the bounds - r2d and the hit mirror push-for-push,
// so a window hanging past its host panel's edge draws AND hit-tests
// there - then the chrome (popup_frame_draw, the split look seam every
// floating window wears), the content panel (`spacing` is the one
// caller difference: the gui's own overlays flow their theme's, menu
// windows lay their rows flush), the keyless wheel claim (an open
// overlay eats the wheel over the panel beneath) and the content clip
// pair. pop_overlay_panel pops exactly this, in reverse; the layer
// push and its end stay with the caller (each end guards its own
// stratum before popping anything).
inline void push_overlay_panel(GuiContext& gui, LayoutCursor& layout,
                               const ChromeTheme& theme, const char* label,
                               const Rect& bounds, float spacing) {
    // The clip ESCAPE opens on the shadow's bounds, not the panel's (P5):
    // a themed shadow spreads past the window rect, and the escape exists
    // exactly so a floating window may paint past its host's clip. The
    // HIT escape stays at the bounds - a shadow is not a target.
    const Rect escape = shadow_bounds(bounds, theme);
    r2d::push_clip_escape(escape.x, escape.y, escape.width, escape.height);
    gui.push_hit_clip_escape(bounds);
    paint(theme, &WidgetPainters::popup_frame, &popup_frame_draw, bounds,
          theme);
    const Rect content =
        layout.begin_panel(bounds, theme.padding, spacing);
    gui.register_wheel_claim(bounds, nullptr);
    r2d::push_clip(content.x, content.y, content.width, content.height);
    gui.push_hit_clip(content);
    gui.ids().push(label);
}

// push_overlay_panel's matching pop. Unconditional by design: the
// overlay ends all guard on their stratum first, so a stray pop cannot
// eat an outer scope.
inline void pop_overlay_panel(GuiContext& gui, LayoutCursor& layout) {
    gui.ids().pop();
    r2d::pop_clip();
    gui.pop_hit_clip();
    layout.end_panel();
    r2d::pop_clip();
    gui.pop_hit_clip();
}

// --- the row idioms every citizen widget shares ---------------------------
// The same moves, spelled once: the citizenship ladder (begin_row), the
// fill-width resolve, the Enter/Space edge, the focus ring, the disabled
// dim, the face ladder (and its bare-list exception), and the one label
// draw. Every family file reads as the moves; the spelling - and its
// reasoning - lives here, inline beside label_top above.

// Fill-width: a negative width means "the rest of the line" - the one
// size the caller cannot know before placing - resolved against the
// cursor, then clamped so a past-the-edge row never draws mirrored.
inline void resolve_width(float& width, const LayoutCursor& layout) {
    if (width < 0.0f) {
        width = layout.remaining_width();
    }
    width = std::max(width, 0.0f);
}

// Enter or Space on the focused widget: the row's keyboard activation,
// edge-only - a click with no pointer involved, and only while THIS
// widget holds the focus.
inline bool key_activated(const GuiContext& gui, WidgetId id) {
    return gui.is_focused(id) &&
           (gui.input().key_pressed[ws::input::keys::kEnter] ||
            gui.input().key_pressed[ws::input::keys::kSpace]);
}

// The focus ring: the on-accent outline behind `body` - the rect the
// widget itself paints - so Tab navigation is legible. The draw is a
// SOLID rounded quad expanded by the theme's focus_ring_width that the
// body then masks to a ring (the behind-body form: a true stroke would
// need the body's face to repaint its middle, which the ring must not
// know), so body must be exactly what covers the row: a full-face row
// (a button's) passes the row rect; a partial one (the slider's rail,
// the checkbox's box) passes the part - the row's exposed area would
// otherwise flood with the accent the moment focus lands. `radius` is
// the body's own rounding; the circle and pill bodies pass their
// half-height. The width is the theme's focus_ring_width (P5, was a
// hardcoded 1 - the stock default keeps every ring at today's weight);
// the expansion grows with it so a thicker ring reads as a thicker
// ring, not a halo. Skipped for degenerate rects - a zero-width body
// would show the ring with nothing in it.
//
// ring_draw is the draw half's spelling: focus arrives as a value the
// behavior already captured, so a look never reads the context.
// focus_ring (the unsplit widgets' convenience) delegates here.
inline void ring_draw(bool focused, const Rect& body, const ChromeTheme& theme,
                      float radius) {
    if (focused && body.width > 0.0f && body.height > 0.0f) {
        const float w = std::max(1.0f, theme.focus_ring_width);
        r2d::draw_rounded_quad(body.x - w, body.y - w, body.width + 2.0f * w,
                               body.height + 2.0f * w, radius + w,
                               theme.control_on);
    }
}

inline void focus_ring(const GuiContext& gui, WidgetId id, const Rect& body,
                       const ChromeTheme& theme, float radius) {
    ring_draw(gui.is_focused(id), body, theme, radius);
}

// The common spelling: the body wears the theme's control rounding.
inline void ring_draw(bool focused, const Rect& body,
                      const ChromeTheme& theme) {
    ring_draw(focused, body, theme, theme.corner_radius);
}

// The common spelling: the body wears the theme's control rounding.
inline void focus_ring(const GuiContext& gui, WidgetId id, const Rect& body,
                       const ChromeTheme& theme) {
    focus_ring(gui, id, body, theme, theme.corner_radius);
}

// The disabled dim: the theme's alpha under the lock, 1.0 the identity
// for the live states - the one factor every non-face color rides.
inline float dim_factor(WidgetState state, const ChromeTheme& theme) {
    return state == WidgetState::Disabled ? theme.disabled_alpha : 1.0f;
}

// The face a control row wears for a state: the four-way ladder, dead
// first - the dead face covers idle, hover and press (the whole row
// reads locked), and the pressed face owns the row even when the
// pointer drags off it (state()'s rule). A focused-at-rest row takes
// the plain background: the ring is its look, not a face.
inline std::uint32_t control_face(WidgetState state,
                                  const ChromeTheme& theme) {
    if (state == WidgetState::Disabled) {
        return theme.control_disabled;
    }
    if (state == WidgetState::Pressed) {
        return theme.control_pressed;
    }
    if (state == WidgetState::Hovered) {
        return theme.control_hovered;
    }
    return theme.control_bg;
}

// --- pixel snapping (P6) ------------------------------------------------------
// The stock painters' alignment: static rects and 1px-class strokes snap
// to whole device pixels so a scaled theme's fractional metrics
// (control_height 28 at 1.3 scale = 36.4) land on the pixel grid instead
// of smearing the SDF's antialiasing over every edge. PAINT ONLY - the
// behavior halves never snap (the hit rects stay fractional; only the
// pixels round), and the ANIMATED values (the toggle knob's travel x, a
// slider handle mid-drag) stay unsnapped: a moving element that jumps
// pixel to pixel reads as stepping, and the SDF's AA is the softer
// answer while something moves.

// Half-up rounding, the one spelling (std::round's banker's-rounding
// ties would make 36.5 land differently at 36 and 37).
inline float snap_v(float v) { return std::floor(v + 0.5f); }

// The rect snap: origin rounds, the edges round in place and the size
// re-derives from them - a snapped rect keeps its snapped edges crisp
// (rounding x and width independently could grow the rect by a pixel on
// the far side).
inline Rect snap_rect(const Rect& r) {
    const float x = snap_v(r.x);
    const float y = snap_v(r.y);
    const float x2 = snap_v(r.x + r.width);
    const float y2 = snap_v(r.y + r.height);
    return {x, y, std::max(0.0f, x2 - x), std::max(0.0f, y2 - y)};
}

// The pill shapes' radius (P5): the theme's radius_pill when a skin set
// one, else the shape's OWN half-height - the full pill, the stock look.
// (ChromeTheme::pill_radius() falls back to corner_radius, the radius
// ROLES' shared rule; the toggle track and the scrollbar thumb predate
// that fallback and stay full pills unless a theme says otherwise.)
inline float pill_or_half(const ChromeTheme& theme, float half_height) {
    return theme.radius_pill >= 0.0f ? theme.radius_pill : half_height;
}

// The bare-list face: the ladder minus its resting rung. Selectable
// rows and table rows draw no face at all until hover, press or the
// lock marks them - an untouched row is text on the parent's chrome,
// and a focused one wears the ring, not a face. nullopt: draw nothing.
inline std::optional<std::uint32_t> list_face(WidgetState state,
                                              const ChromeTheme& theme) {
    if (state == WidgetState::Disabled) {
        return theme.control_disabled;
    }
    if (state == WidgetState::Pressed) {
        return theme.control_pressed;
    }
    if (state == WidgetState::Hovered) {
        return theme.control_hovered;
    }
    return std::nullopt;
}

// The channel-wise blend of two packed colors at t in [0, 1]: exact at
// both ends (t = 0 answers a byte-for-byte, t = 1 answers b), so the
// blend never shifts the instant look.
inline std::uint32_t mix_colors(std::uint32_t a, std::uint32_t b, float t) {
    if (t <= 0.0f) {
        return a;
    }
    if (t >= 1.0f) {
        return b;
    }
    const auto channel = [](std::uint32_t ca, std::uint32_t cb, float k) {
        const float blended =
            static_cast<float>(ca) +
            (static_cast<float>(cb) - static_cast<float>(ca)) * k;
        return static_cast<std::uint32_t>(blended + 0.5f);
    };
    const std::uint32_t r = channel(a >> 24, b >> 24, t);
    const std::uint32_t g = channel((a >> 16) & 0xFFu, (b >> 16) & 0xFFu, t);
    const std::uint32_t bl = channel((a >> 8) & 0xFFu, (b >> 8) & 0xFFu, t);
    const std::uint32_t al = channel(a & 0xFFu, b & 0xFFu, t);
    return (r << 24) | (g << 16) | (bl << 8) | al;
}

// The alpha-only fade of a packed color at t in [0, 1]: exact at both
// ends, the channel the "face fades IN from transparent" travelers use
// (a bare-list row blends nothing - its hover face arrives).
inline std::uint32_t fade_alpha(std::uint32_t color, float t) {
    if (t <= 0.0f) {
        return color & 0xFFFFFF00u;  // fully transparent, hue kept
    }
    if (t >= 1.0f) {
        return color;
    }
    const float a = static_cast<float>(color & 0xFFu) * t;
    return (color & 0xFFFFFF00u) | static_cast<std::uint32_t>(a + 0.5f);
}

// The overlay scopes' fade bookkeeping (P4): one TYPE for the side
// table, shared by the open and closed branches of every overlay scope
// (two same-named local structs would be two distinct types - two
// tables - and the closed branch's re-arm would never reach the open
// branch's state).
struct OverlayFade {
    bool was_open = false;
};

// The id the overlay fade keys: the label's own scope, entered just
// long enough to derive a RESERVED id inside it. The fade stays
// per-anchor (two overlays sharing a label under one scope are one
// window), yet the key sits in the reserved family no label or index
// can spell, so the fresh-open reset's clear_persistent_state can
// never touch the ANCHOR widget's own state under the same label id -
// the rest clock tooltip_delayed banks there, and so do the rows' face
// travelers. (The fade once keyed the anchor's id itself: the first
// tooltip a widget ever showed erased its own hover clock on the very
// frame it fired, the hint blinked out for another full delay and
// healed only because the closed re-arm branch never runs for a
// hover-gated scope - the "flickers the first time only" defect.)
inline WidgetId overlay_fade_id(IdStack& ids, const char* label) {
    ids.push(label);
    const WidgetId fade = ids.internal_id("fade");
    ids.pop();
    return fade;
}

// The overlay fade's tint: white with the alpha scaled by t - a pure
// fade, exact at both ends (t = 1 is the identity tint, t = 0 hides
// everything - the traveler's first frame draws nothing, the fade-in).
inline std::uint32_t fade_tint(float t) {
    if (t <= 0.0f) {
        return 0xFFFFFF00u;
    }
    if (t >= 1.0f) {
        return 0xFFFFFFFFu;
    }
    const std::uint32_t a = static_cast<std::uint32_t>(t * 255.0f + 0.5f);
    return 0xFFFFFF00u | a;
}

// The control face a row wears, P4's blend included: the plain ladder
// when no animation speaks (hover_t < 0 - hand-built paints, disabled
// themes), the resting face blended toward its hover face otherwise.
// Pressed and dead stay INSTANT whatever the traveler says - latency
// beats smoothness on the states that confirm a touch.
inline std::uint32_t control_face_of(const WidgetPaint& paint,
                                     const ChromeTheme& theme) {
    if (paint.hover_t < 0.0f || paint.state == WidgetState::Pressed ||
        paint.state == WidgetState::Disabled) {
        return control_face(paint.state, theme);
    }
    return mix_colors(theme.control_bg, theme.control_hovered, paint.hover_t);
}

// The bare-list face a row wears, P4's fade included: nothing at rest
// (as ever), the hover face fading IN on the traveler when animation
// speaks. Pressed and dead stay instant; the disabled scope's dim still
// rides the caller's dim_by.
inline std::optional<std::uint32_t> list_face_of(const WidgetPaint& paint,
                                                 const ChromeTheme& theme) {
    if (paint.hover_t >= 0.0f && paint.state == WidgetState::Hovered) {
        return fade_alpha(theme.control_hovered, paint.hover_t);
    }
    return list_face(paint.state, theme);
}

// The selected-list face: live states keep the bare-list ladder, so a
// hovered or pressed selection never loses its feedback. At rest the
// selection fades into a quiet full-row face. A focused bare row takes
// the same body to mask ring_draw's behind-body stroke.
inline std::optional<std::uint32_t> selected_list_face_of(
    const WidgetPaint& paint, float selection_t, const ChromeTheme& theme) {
    if (const auto live = list_face_of(paint, theme)) {
        return live;
    }
    const float amount = std::min(std::max(selection_t, 0.0f), 1.0f);
    if (amount > 0.0f) {
        return fade_alpha(theme.control_bg, amount);
    }
    if (paint.focused) {
        return theme.control_bg;
    }
    return std::nullopt;
}

// One label draw for every row: the fitted text through the font's line
// box, or (fontless) the v1 bar at the fitted advance - vertically
// centered like label_top, at the caller's x (centered, left or right
// of the row is the widget's choice). One fit serves both themes: the
// font draws the returned text, the bar the returned advance; nothing
// drawable draws nothing. The optional face override supplies the strong
// hierarchy face without changing the shared fitting and snapping.
inline void draw_label(float x, float row_top, float row_height,
                       const LabelFit& fit, std::uint32_t color,
                       const ChromeTheme& theme,
                       const r2d::Font* font = nullptr) {
    if (fit.advance <= 0.0f) {
        return;
    }
    // The label's origin snaps (P6): a fractional row center must not
    // smear every glyph over a pixel boundary - the box top snaps, in
    // whichever branch draws.
    x = snap_v(x);
    const r2d::Font* face = font != nullptr ? font : theme.font;
    if (face != nullptr) {
        const float top = row_top + (row_height - face->line_height()) * 0.5f;
        r2d::draw_text(x, snap_v(top), fit.text, *face, color);
    } else {
        const float bar_height = row_height * 0.5f;
        r2d::draw_quad(x, snap_v(row_top + (row_height - bar_height) * 0.5f),
                       fit.advance, bar_height, color);
    }
}

// --- the atom row's walk (T6) ----------------------------------------------
// Where a row paints into. `box_width` is what the row is
// centered/left-aligned INSIDE; `budget` is what it must FIT. They are
// different numbers in every one of the three callers - a button centers
// its label in the room the icon leaves but truncates against that room
// minus the face's padding - which is why they are separate fields with
// separate names rather than one width.
struct AtomPlacement {
    float x = 0.0f;            // the box's left edge
    float box_width = 0.0f;    // the alignment box
    float budget = 0.0f;       // the shrink budget
    bool center = false;       // false = left-aligned at x
    float row_top = 0.0f;      // the row's vertical top
    float row_height = 0.0f;   // the row's vertical height
    std::uint32_t color = 0;   // the atoms' color
};

// Walks a row into `place`, fitted to its budget. Out of line
// (widgets_atoms.cpp): it needs the private draw_label, and it is the one
// spelling every painter's `*_draw_atoms` entry point ends at.
//
// THE SHRINK RULE - at most ONE ellipsis, on the LAST text atom only.
// Everything else keeps its natural width and never calls fit_text, so at
// most one atom ever writes `scratch`. That is what makes the walk safe
// with a single shared scratch buffer, and what makes a row's truncation
// legible (one "...", not one per atom).
//
// TWO PASSES. Pass 0 measures (no draw, no fit call unless shrinking, and
// then ONE advance-only call); pass 1 paints left to right, fitting each
// text atom at its own room and consuming the answer through draw_label
// before the next atom can touch the scratch. The double call for the
// shrink target is safe because fit_text is deterministic and nothing
// painted after the last TEXT atom (icons/gaps only) writes the scratch.
void paint_atoms_at(const AtomRow& row, const AtomPlacement& place,
                    const ChromeTheme& theme, char* scratch,
                    std::size_t scratch_bytes);

// --- the '&' mnemonic spelling (T10; lifted for the menus' split) -----------
// The menus' shared spelling. It lives HERE rather than in a menu TU
// because T10's split cut the file that owned it in half: the chain
// (widgets_menus.cpp) parses a label to MEASURE it, and the item draws
// (widgets_menu_items.cpp) parse it to DRAW it - and one rule must not
// fork into two files. Both halves already include this header, and a
// label's mnemonic is exactly the kind of shared contract
// kLabelScratchBytes already is. Only the PARSE is shared: the underline
// is drawn by the item rows alone, so it stayed with them.

// The '&X' spelling, parsed: the stripped text (always built into
// `scratch` - a "##" display cut leaves the view un-terminated at the
// marker, so pointing at the caller's bytes is never safe), the
// mnemonic's character UPPERCASED (the key codes the Alt match reads),
// and its byte offset in the stripped text - where the underline and
// the match both sit. "&X" strips the ampersand and names X; "&&" is one
// literal ampersand; a trailing '&' is literal; only the FIRST mnemonic
// counts (later '&'s drop, their characters stay).
struct Mnemonic {
    const char* text = nullptr;  // the scratch's stripped bytes
    char ch = 0;                 // 0: no mnemonic in this label
    int index = -1;              // the stripped text's offset of the char
};

inline Mnemonic parse_mnemonic(const char* label, char* scratch,
                               std::size_t bytes) {
    Mnemonic m;
    m.text = scratch;
    scratch[0] = '\0';
    if (label == nullptr) {
        return m;
    }
    const std::string_view src = label_display(label);
    std::size_t out = 0;
    for (std::size_t i = 0; i < src.size() && out + 1 < bytes; ++i) {
        const char c = src[i];
        if (c != '&') {
            scratch[out++] = c;
            continue;
        }
        if (i + 1 >= src.size()) {
            scratch[out++] = '&';  // a trailing ampersand is literal
        } else if (src[i + 1] == '&') {
            scratch[out++] = '&';  // "&&" collapses to one literal
            ++i;
        } else if (m.ch == 0) {
            m.ch = static_cast<char>(
                std::toupper(static_cast<unsigned char>(src[i + 1])));
            m.index = static_cast<int>(out);  // the char lands here next
        }
        // A SECOND "&X": the ampersand drops and the character stays.
    }
    scratch[out] = '\0';
    return m;
}

// --- the split widgets' ladder and fold ------------------------------------
// The behavior/draw seam's two shared spells. A split widget composes
// three moves: begin_widget_row places and identifies, the behavior
// runs the citizenship and the interaction, the draw paints the result.

// The ladder's first half: the fill-width resolve, the id from the
// label, the placed rect - everything before the citizenship. The
// registration and state() belong to the behavior half next, which keeps
// their order (registration BEFORE state(): a press's focus claim reads
// it).
struct RowLayout {
    WidgetId id;
    Rect rect;
};

inline RowLayout begin_widget_row(GuiContext& gui, LayoutCursor& layout,
                                  const ChromeTheme& theme, const char* label,
                                  float width) {
    resolve_width(width, layout);
    const WidgetId id = gui.ids().id(label);
    return {id, layout.next(width, theme.control_height)};
}

// The behavior half's opening fold: the focusable registration (unless
// dead - Tab walks past), state()'s one hit-test, and the focus read the
// draw's ring keys on - taken after state(), because a press's focus
// claim latches inside it. Deliberately theme-free (the behavior
// contract): P4's face traveler folds in the COMPOSED widget, which
// owns the theme - see fold_hover_t below.
inline WidgetPaint begin_widget_paint(GuiContext& gui, WidgetId id,
                                      const Rect& rect, bool disabled,
                                      const HitShape& hit_shape = {}) {
    if (!disabled) {
        gui.register_focusable(id);
    }
    WidgetPaint paint;
    const WidgetResult fold = gui.state(id, rect, disabled, hit_shape);
    paint.state = fold.state;
    paint.hit = fold.hit;
    paint.focused = gui.is_focused(id);
    // T9's edge pair, folded here because this is the ONE place every
    // widget in the set opens its paint - so every widget reports its
    // focus transition, including a custom one a host composes off the
    // behavior seam, instead of forty widgets each remembering to ask.
    // The focus read above is deliberately AFTER state() (a press's
    // claim latches inside it) and so is this pair, which is what makes
    // the press that takes the focus report an ARRIVAL on the same frame
    // it happened rather than the next one. The deferred movers - Tab,
    // the arrows, the press-elsewhere clear - land at end_frame, where
    // no widget runs, so their edge rides one frame and every row sees
    // it on the frame it actually runs. A disabled row never gets
    // either: it registered no focusable, so it never held the focus and
    // never can.
    if (!disabled) {
        paint.focus_gained = gui.focus_arrived(id);
        paint.focus_lost = gui.focus_left(id);
    }
    return paint;
}

// P4's face traveler, the composed widget's fold: the hover blend value
// under the behavior's id, INSTANT (0 or 1 exactly) whenever the theme's
// motion is off. It rides hover_toward, NOT animate_toward: the two fold
// separate side-table types (HoverTravel vs Travel), so a citizen that
// also folds a value of its own under the same id - selectable and
// tree_node's selection face, toggle_switch's knob, the tab strip's
// accent - gets two floats instead of one. Sharing one float made the
// fold pair pull each other part-way and BOTH settle short of 1.0 (a
// selected selectable rested its face at ~62% instead of full).
inline void fold_hover_t(GuiContext& gui, WidgetId id, WidgetPaint& paint,
                         const ChromeTheme& theme) {
    paint.hover_t = gui.hover_toward(
        id,
        paint.state == WidgetState::Hovered || paint.state == WidgetState::Pressed
            ? 1.0f
            : 0.0f,
        motion_duration(theme));
}

// --- T9: the click-pair clock ------------------------------------------------
//
// The "two presses soon, near the same spot" detector behind
// WidgetPaint::double_clicked - the gesture every desktop look answers
// and the gui set never had, which is why widgets_plot had to hand-roll
// its own pair (click_clock, from ws::plotmath's shared constants) to
// reset a manual view.
//
// This lives in the WIDGET layer, not in GuiContext's hit-testing core,
// and that placement is the whole design: a widget folds one of these out
// of its own persistent_state, exactly as MenuState hand-rolls
// watch/watch_age for the long press. The hit core stays untouched - it
// still answers hover, press, click and nothing about pairs - so there is
// no per-pointer gesture memory added to the one path every widget takes,
// and no frame-time cost at all for a widget that never folds a clock.
// The trade is that the clock is per WIDGET, so a widget that wants pairs
// opts in by folding, not by default.
//
// Four scalars, one table slot, warm from the second frame: the age of the
// last press on this id, where it landed, and whether it is still a
// candidate. No allocation on any path after the first fold (the side
// table's slot is per type and its value is per (context, id)).
//
// The age sentinel: a "never pressed" that cannot read as "just pressed".
// A clock starts here and a spent pair returns to it, so the comparison
// against the theme's window has one meaning rather than two (an unbounded
// counter would eventually exceed any window too, and a fresh clock would
// report a pair on its first press after a long idle).
inline constexpr float kClickNeverPressed = 1.0e9f;

struct ClickClock {
    float age = kClickNeverPressed;
    float x = 0.0f;  // the last press's screen point (drag_threshold's domain)
    float y = 0.0f;
};

// The fold, at the composed widget where the theme lives (the same place
// fold_hover_t runs): reads this frame's press edge, decides whether the
// press landing on this row is the SECOND of a pair, and writes the one
// flag a look reads. Sets paint.double_clicked and nothing else.
//
// The press edge is `mouse_pressed`, not HitTest - a HitTest answers
// whether the pointer is down on the row, which stays true for the whole
// hold, so it cannot tell the frame a press BEGAN. What identifies the row
// under that press is `hit.pressed`: state() claims the press owner at the
// edge, so a press that began on this row is active on it from the first
// frame - which is why the pair reports on the press frame instead of
// waiting for the release `clicked` waits for.
//
// A third press opens a NEW pair and reports false (it is the third press,
// not a second), so a triple is "click, double, click" to a consumer
// counting flags rather than one event plus a confused counter. A press
// outside the pixel window re-arms instead of reporting, for the same
// reason.
//
// The cost, stated plainly: one warm side-table entry per folded widget,
// stamped every frame. It is NOT gated on hover, because gating it would
// let a press, an excursion off the row and a return read as a pair
// however long the excursion took - a time window must keep counting time
// while the cursor is elsewhere. Bounded by the widget count, twelve bytes
// an entry, and swept by sweep_persistent_state like any other state; a
// widget that folds no clock keeps no entry.
inline void fold_double_click(GuiContext& gui, WidgetId id, WidgetPaint& paint,
                             const ChromeTheme& theme) {
    if (paint.state == WidgetState::Disabled) {
        return;  // a dead row takes no gesture, pair or otherwise
    }
    ClickClock& clock = gui.persistent_state<ClickClock>(id);
    const ws::input::InputFrame& in = gui.input();
    if (in.mouse_pressed[ws::input::mouse::kLeft] != 0 && paint.hit.pressed) {
        if (clock.age <= theme.double_click_time &&
            std::fabs(in.mouse_x - clock.x) <= theme.drag_threshold &&
            std::fabs(in.mouse_y - clock.y) <= theme.drag_threshold) {
            paint.double_clicked = true;
            clock.age = kClickNeverPressed;  // the pair is spent
            return;
        }
        clock.age = 0.0f;  // this press opens a window
        clock.x = in.mouse_x;
        clock.y = in.mouse_y;
        return;
    }
    // Every other frame the open window ages, and closes when it passes
    // the theme's metric - so the SECOND thing the metric decides is how
    // long the first press stays pressable, which is the half a skin tunes
    // when it tunes a double-click.
    if (clock.age > theme.double_click_time) {
        clock.age = kClickNeverPressed;
    } else {
        clock.age += in.dt_seconds;
    }
}

// --- the shared text-field keyboard ------------------------------------------
// One spelling of the whole editing keyboard, walked by BOTH fields:
// the single-line text_input and the multi-line text_editor (which
// adds its vertical walk around the call). Everything here is the
// field's own cluster: the caret keys (Ctrl+arrows walk words), the
// deleters (Ctrl eats a word), typing, the clipboard trio, select-all,
// Escape's selection drop and the undo/redo pair - all through the
// EditBuffer verbs and the history riding in TextInputState, so the
// two widgets can never disagree about an edit. The behavior halves
// own everything else: the pointer placement, the pixel mapping, the
// editor's Up/Down/paragraph walk (it needs the goal column, which is
// the editor's persistent state).

// The single-line field's Up/Down story: the classic Win32/EDIT
// mapping (Up = Home, Down = End), which a field whose vertical keys
// mean something else - the numeric stepper - opts out of.

// How the shared cluster reads its keys: see TextFieldKeys below.
struct TextFieldKeys {
    bool multiline = false;  // Enter breaks lines; Home/End bound lines
    bool vertical_home_end = true;  // single-line Up/Down -> Home/End
    bool (*filter)(std::uint32_t) = &is_insertable;
};

struct TextFieldKeysResult {
    bool changed = false;     // the buffer changed (typing, deletes, ...)
    bool caret_moved = false; // any caret/selection move (the editor's
                              // goal-column reset keys off it)
};

inline bool text_edit_shift(const ws::input::InputFrame& in) {
    return in.key_down[static_cast<std::size_t>(ws::input::keys::kLeftShift)] ||
           in.key_down[static_cast<std::size_t>(ws::input::keys::kRightShift)];
}

inline bool text_edit_ctrl(const ws::input::InputFrame& in) {
    return in.key_down[static_cast<std::size_t>(
               ws::input::keys::kLeftControl)] ||
           in.key_down[static_cast<std::size_t>(
               ws::input::keys::kRightControl)];
}

// The caret move every key funnels through: Shift extends from the
// anchor, plain collapses it onto the caret - the rule every editor
// spells - and the blink rewinds (a move is work).
inline void text_edit_move(EditBuffer& eb, TextInputState& edit, int to,
                           bool shift) {
    eb.caret = to;
    if (!shift) {
        eb.anchor = to;
    }
    edit.blink = 0.0f;
}

// The frame's shared clock half: the blink phase advances, hitches
// rewind, and the focus's arrival shows the caret solid.
inline void text_edit_clock(TextInputState& edit, float dt, bool focused) {
    edit.blink += dt;
    if (edit.blink >= 1.0f) {
        edit.blink -= 1.0f;
        if (edit.blink >= 1.0f) {
            edit.blink = 0.0f;  // a hitched frame restarts the phase
        }
    }
    if (focused && !edit.was_focused) {
        edit.blink = 0.0f;  // arrival shows the caret solid
    }
}

// The IME commit edge, shared: a composition that ended this frame is
// OLDER than any glyphs typed after it, so it lands before them -
// through the history, as one recorded step (a selection dies under
// it, the typing rule). Call it whenever the field can edit.
inline bool text_field_ime_commit(GuiContext& gui, EditBuffer& eb,
                                  TextInputState& edit,
                                  const ws::input::Preedit& ime,
                                  bool (*filter)(std::uint32_t)) {
    (void)gui;
    if (ime.commit.empty()) {
        return false;
    }
    const int pen = edit.history.replace_filtered(
        eb, eb.sel_lo(), eb.sel_hi(), ime.commit.c_str(), filter,
        TextEditCoalesce::none);
    if (pen < 0) {
        return false;
    }
    edit.blink = 0.0f;
    return true;
}

// Editing arrows belong to the focused field, even at a document boundary
// or while an active IME composition defers the ordinary edit cluster.
// Spending both press and repeat edges keeps end_frame's spatial resolver
// from applying the same key a second time. Vertical ownership is opt-in:
// numeric fields and the command palette give Up/Down another meaning.
inline void consume_text_arrows(GuiContext& gui, bool vertical) {
    for (const int key : {ws::input::keys::kLeft, ws::input::keys::kRight}) {
        if (gui.key_pressed_or_repeated(key)) {
            gui.consume_key(key);
        }
    }
    if (vertical) {
        for (const int key : {ws::input::keys::kUp, ws::input::keys::kDown}) {
            if (gui.key_pressed_or_repeated(key)) {
                gui.consume_key(key);
            }
        }
    }
}

// The keyboard itself. Call it inside the focused-and-live gate, with
// the composition's own deferral already decided (the IME owns the
// keyboard while a composition stands). Order matters and is the
// single-line field's own documented order: caret keys first, then
// undo/redo, deleters before typing (an old span leaves before new
// glyphs land), the clipboard last. Deleters and undo/redo honor the
// OS auto-repeat (the held-key rule); Home/End and the clipboard read
// fresh presses only.
inline TextFieldKeysResult text_field_keys(GuiContext& gui, EditBuffer& eb,
                                           TextInputState& edit,
                                           const TextFieldKeys& keys) {
    namespace keysns = ws::input::keys;
    TextFieldKeysResult out;
    const ws::input::InputFrame& in = gui.input();
    const bool shift = text_edit_shift(in);
    const bool ctrl = text_edit_ctrl(in);
    const auto move = [&](int to) {
        text_edit_move(eb, edit, to, shift);
        out.caret_moved = true;
    };

    // The caret keys: cluster steps plain, word steps under Ctrl;
    // Home/End bound the line (the whole buffer single-line), Ctrl
    // taking them to the document's ends; the single-line Up/Down ride
    // Home/End (the classic mapping) unless the field opted out - the
    // editor handles its own vertical walk around this call.
    if (gui.key_pressed_or_repeated(keysns::kLeft)) {
        move(ctrl ? word_start(eb.buf, eb.len, eb.caret)
                  : eb.cluster_start(eb.caret));
    }
    if (gui.key_pressed_or_repeated(keysns::kRight)) {
        move(ctrl ? word_end(eb.buf, eb.len, eb.caret)
                  : eb.cluster_end(eb.caret));
    }
    const bool home = in.key_pressed[static_cast<std::size_t>(keysns::kHome)];
    const bool end = in.key_pressed[static_cast<std::size_t>(keysns::kEnd)];
    if (home) {
        const int to = keys.multiline && !ctrl
                           ? line_start(eb.buf, eb.len, eb.caret)
                           : 0;
        move(to);
    }
    if (end) {
        const int to = keys.multiline && !ctrl
                           ? line_end(eb.buf, eb.len, eb.caret)
                           : eb.len;
        move(to);
    }
    if (!keys.multiline && keys.vertical_home_end) {
        if (gui.key_pressed_or_repeated(keysns::kUp)) {
            move(0);
        }
        if (gui.key_pressed_or_repeated(keysns::kDown)) {
            move(eb.len);
        }
    }
    // The caret has had first refusal; now spend every owned edge, even
    // when the move clamped at a buffer/line boundary. The multiline
    // editor consumes its separate vertical walk at its own call site.
    consume_text_arrows(gui, !keys.multiline && keys.vertical_home_end);
    if (ctrl && in.key_pressed[static_cast<std::size_t>(keysns::kA)]) {
        eb.anchor = 0;  // select all: the anchor says it
        eb.caret = eb.len;
        edit.blink = 0.0f;
        out.caret_moved = true;
    }
    if (in.key_pressed[static_cast<std::size_t>(keysns::kEscape)]) {
        // Escape's one job: drop the selection. The drop SPENDS the
        // key - consume_escape, only when a selection actually stood -
        // so the popup or dialog behind the field keeps its claim that
        // frame: one Escape abandons the edit, the next one closes the
        // overlay.
        if (eb.has_selection()) {
            eb.collapse(eb.caret);
            edit.blink = 0.0f;
            out.caret_moved = true;
            gui.consume_escape();
        }
    }

    // The undo/redo pair, before the deleters (an undo answers the
    // frame's earlier steps, and its restored caret is where the
    // frame's own typing would land). Held keys keep walking - the
    // held Ctrl+Z of every editor.
    if (ctrl && !shift &&
        gui.key_pressed_or_repeated(keysns::kZ)) {
        if (edit.history.undo(eb)) {
            edit.blink = 0.0f;
            out.changed = true;
        }
    }
    if (ctrl && (gui.key_pressed_or_repeated(keysns::kY) ||
                 (shift &&
                  gui.key_pressed_or_repeated(keysns::kZ)))) {
        if (edit.history.redo(eb)) {
            edit.blink = 0.0f;
            out.changed = true;
        }
    }

    // Deleters: a selection dies whole; plain keys eat one cluster,
    // Ctrl one word. The runs coalesce - a held Backspace is one undo
    // step - while the word deletes stand alone.
    const bool backspace =
        gui.key_pressed_or_repeated(keysns::kBackspace);
    const bool delete_key =
        gui.key_pressed_or_repeated(keysns::kDelete);
    if (backspace || delete_key) {
        int lo = -1;
        int hi = -1;
        TextEditCoalesce kind = TextEditCoalesce::none;
        if (eb.has_selection()) {
            lo = eb.sel_lo();
            hi = eb.sel_hi();
        } else if (backspace && ctrl) {
            lo = word_start(eb.buf, eb.len, eb.caret);
            hi = eb.caret;
        } else if (backspace) {
            lo = eb.cluster_start(eb.caret);
            hi = eb.caret;
            kind = TextEditCoalesce::deletion_back;
        } else if (ctrl) {
            lo = eb.caret;
            hi = word_end(eb.buf, eb.len, eb.caret);
        } else {
            lo = eb.caret;
            hi = eb.cluster_end(eb.caret);
            kind = TextEditCoalesce::deletion_forward;
        }
        if (edit.history.replace(eb, lo, hi, nullptr, 0, kind) >= 0) {
            out.changed = true;
        }
        edit.blink = 0.0f;
    }

    // Enter breaks the line in a multi-line editor: one '\n' through
    // the filter's whole-span path, the edge consumed with it (a
    // dialog behind the box does not also answer the key). Ctrl+Enter
    // is NOT taken - the app's submit chord, reported by the editor's
    // own result.
    if (keys.multiline && !ctrl &&
        gui.key_pressed_or_repeated(keysns::kEnter) && keys.filter('\n')) {
        const char nl = '\n';
        if (edit.history.replace(eb, eb.sel_lo(), eb.sel_hi(), &nl, 1,
                                 TextEditCoalesce::none) >= 0) {
            out.changed = true;
            edit.blink = 0.0f;
            gui.consume_key(keysns::kEnter);
        }
    }

    // Typing: the frame's codepoints through the field's filter, each
    // landing as its WHOLE UTF-8 span. Word characters coalesce (one
    // undo step per word); a space or punctuation commits the run.
    for (std::uint32_t cp : in.text_input) {
        if (!keys.filter(cp)) {
            continue;
        }
        char bytes[4];
        const int span = utf8_encode(cp, bytes);
        if (span <= 0) {
            continue;  // not a scalar value: no byte-cast aliasing lands
        }
        const TextEditCoalesce kind =
            word_class(cp) == TextWordClass::word
                ? TextEditCoalesce::typing
                : TextEditCoalesce::none;
        const int pen =
            edit.history.replace(eb, eb.sel_lo(), eb.sel_hi(), bytes, span,
                                 kind);
        if (pen < 0) {
            break;  // the room refused the span: the rest drops
        }
        edit.blink = 0.0f;
        out.changed = true;
    }

    // The clipboard trio - only a selection copies or cuts, and a
    // paste lands at the caret replacing the selection first, like
    // typing, as ONE recorded step. An unwired seam makes all three
    // no-ops (the context's own contract; Android keeps one today).
    if (ctrl &&
        (in.key_pressed[static_cast<std::size_t>(keysns::kC)] ||
         in.key_pressed[static_cast<std::size_t>(keysns::kX)]) &&
        eb.has_selection()) {
        // The one allocation an explicit copy may make: a mid-buffer
        // range is not NUL-terminated, and the seam speaks C strings.
        gui.set_clipboard_text(
            std::string(eb.buf + eb.sel_lo(), eb.buf + eb.sel_hi()).c_str());
        if (in.key_pressed[static_cast<std::size_t>(keysns::kX)]) {
            if (edit.history.replace(eb, eb.sel_lo(), eb.sel_hi(), nullptr,
                                     0, TextEditCoalesce::none) >= 0) {
                out.changed = true;
            }
            edit.blink = 0.0f;
        }
    }
    if (ctrl && in.key_pressed[static_cast<std::size_t>(keysns::kV)]) {
        const char* pasted = gui.get_clipboard_text();
        if (pasted != nullptr) {
            const int pen = edit.history.replace_filtered(
                eb, eb.sel_lo(), eb.sel_hi(), pasted, keys.filter,
                TextEditCoalesce::none);
            if (pen >= 0) {
                edit.blink = 0.0f;
                out.changed = true;
            }
        }
    }
    return out;
}

// --- the semantic annotation emission (T7) -----------------------------------
// One spelling for every widget's annotation, macro-gated so an app
// that ships no a11y consumer compiles the whole layer away: with
// WS_UI_SEMANTICS off the call sites expand to `((void)0)` - no branch,
// no store, and no evaluation of the arguments either, which is what
// makes the off build genuinely free rather than cheap. With it on, the
// runtime switch (set_semantics_enabled) still decides per context.
//
// WHY A MACRO AND NOT AN EMPTY INLINE FUNCTION. An empty inline
// function still evaluates its arguments and still costs a call at
// /Od; ~25 call sites across ~15 files would each need an #if to
// escape that, and #if around a call in every family file is noise a
// reader has to skip past. One macro in the shared private header is
// the single place the switch is visible.
//
// WHY THE PUSH IS NOT INSIDE `<widget>_behavior`. The behavior halves
// are deliberately label-free and theme-free (RowLayout is {id, rect},
// and begin_widget_paint takes neither) - that is the P0 split contract
// that lets a widget's interaction be tested and re-skinned without its
// look. A semantic node's NAME is the one field a screen reader cannot
// do without, so the push belongs where the label and the behavior's
// answer meet: the composed widget's fold line, one line before its
// paint. Every push below therefore sits beside a paint(...) call, and a
// widget's annotation can never disagree with what it drew.
#if WS_UI_SEMANTICS
#define WS_GUI_NOTE_SEMANTICS(...) \
    ::ws::ui::gui::note_semantic(__VA_ARGS__)
#else
#define WS_GUI_NOTE_SEMANTICS(...) ((void)0)
#endif

// The two bits every WidgetPaint-carrying result contributes. A state
// the result does not carry (a button has no checked) is a bit the
// caller adds through `extra` below, so the fold is one place rather
// than a per-widget spelling of "is it focused".
inline SemanticState paint_state(const WidgetPaint& paint) {
    SemanticState state = SemanticState::none;
    if (paint.focused) {
        state |= SemanticState::focused;
    }
    if (paint.state == WidgetState::Disabled) {
        state |= SemanticState::disabled;
    }
    return state;
}

// The push, three ways in: with a WidgetPaint to fold (the ordinary
// citizen), with an explicit state (a row whose result is not a
// WidgetPaint - a table row's paint, a menu's own fold), or with
// neither (a node with nothing dynamic to say - a panel, a busy
// indicator). They never overlap: a 6th argument that is a WidgetPaint
// binds the first, one that is a SemanticState binds the second, and a
// 5-argument call only the second can take.
inline void note_semantic(GuiContext& gui, Role role, WidgetId id,
                          const Rect& rect, const char* label,
                          const WidgetPaint& paint,
                          SemanticState extra = SemanticState::none,
                          const char* value = nullptr) {
    gui.push_semantic(role, id, rect, label, paint_state(paint) | extra,
                      value);
}

inline void note_semantic(GuiContext& gui, Role role, WidgetId id,
                          const Rect& rect, const char* label,
                          SemanticState state = SemanticState::none,
                          const char* value = nullptr) {
    gui.push_semantic(role, id, rect, label, state, value);
}

}  // namespace ws::ui::gui
