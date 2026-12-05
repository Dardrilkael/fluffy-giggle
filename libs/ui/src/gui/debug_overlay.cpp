// The T8 debug overlay's out-of-line half: GuiContext's recording switch
// and ring (the machinery, always compiled in every configuration so the
// suite can exercise it without a reconfigure), and the draw the host
// calls to see what it recorded. The overlay's value types and its
// public entry point live in include/ws/ui/gui/debug_overlay.hpp.
//
// NOTHING here is macro-gated and NOTHING here runs unless asked: the
// four GuiContext bodies are reachable only through the public switch
// and the per-frame clear, and the draw only through its own call site.
// A build that never mentions the overlay pays for one bool and one null
// pointer on GuiContext, and one branch per hit_test that never fires.

#include <ws/ui/gui/debug_overlay.hpp>

#include <ws/ui/gui/gui_context.hpp>

#include <ws/core/log.hpp>

#include <ws/ui/renderer2d.hpp>

#include "gui/gui.h"  // the detail seam this TU's flag is declared into -
                      // gui.h declares it extern, this TU defines it, and
                      // reset_warn_once() re-arms it for a test
#include "gui/widgets_detail.hpp"  // snap_rect - the stock painters' alignment

#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>

namespace ws::ui::gui {

// The overlay's one warn: the ring filled up and the rest of the frame's
// hit-tests were dropped. NOT in this file's anonymous namespace - it is
// gui.h's detail seam (reset_warn_once re-arms it), the same contract
// every other gui warn rides: a test sees the warning once per test too
// rather than as a process-global landmine. semantics.cpp defines its own
// alongside it.
namespace detail {

bool debug_ring_full_warned = false;

}  // namespace detail

namespace {

// The overlay's palette, taken from the theme's own faces so a skin
// carries the overlay instead of the overlay inventing colours a skin
// cannot correct. One entry per live state the ring records, plus the
// two non-per-widget facts, picked by what the state MEANS rather than
// by where the colour sits in the theme: an owned press is the loudest
// thing on screen (the user is mid-gesture and a wrong read there costs
// a bug), then the keyboard's hot, then a hover, then an idle row, and
// the clip last (it is a boundary, not a widget).
using Palette = std::array<std::uint32_t, 5>;

Palette overlay_palette(const ChromeTheme& theme) {
    return Palette{theme.control_pressed, theme.control_on,
                   theme.accent_hover, theme.border_strong, theme.grid_axis};
}

// One recorded rect drawn as four edges. EDGES, NOT a rounded outline:
// r2d::draw_rounded_outline is a PAIR (the stroke, then an inner quad in
// the surface colour that masks the middle), and an overlay draws over
// whatever is already there - masking each widget's middle would erase
// the screen it is annotating. Four ribbons through draw_line carry no
// face colour, so the picture underneath survives. The rect snaps first
// (the stock painters' alignment): a fractional row must not smear its
// box across a pixel boundary.
void draw_rect_box(const Rect& rect, std::uint32_t color, float thickness) {
    const Rect r = snap_rect(rect);
    if (!(r.width > 0.0f) || !(r.height > 0.0f)) {
        return;  // a fully clipped row owns nothing to box
    }
    const float x2 = r.x + r.width;
    const float y2 = r.y + r.height;
    r2d::draw_line(r.x, r.y, x2, r.y, thickness, color);
    r2d::draw_line(x2, r.y, x2, y2, thickness, color);
    r2d::draw_line(x2, y2, r.x, y2, thickness, color);
    r2d::draw_line(r.x, y2, r.x, r.y, thickness, color);
}

}  // namespace

void GuiContext::set_debug_recording(bool on) {
    if (on) {
        if (debug_ring_ == nullptr) {
            debug_ring_ = std::make_unique<DebugRing>();  // once per session
        }
        debug_ring_->count = 0;
        debug_ring_->overflowed = false;
    } else {
        // Freed, not just emptied: a context that stops recording must
        // not keep a 512-entry table alive for a view nobody asks for.
        debug_ring_.reset();
    }
    debug_recording_ = on;
}

bool GuiContext::debug_recording() const { return debug_recording_; }

void GuiContext::clear_debug_ring_for_frame() {
    if (debug_ring_ == nullptr) {
        return;  // never enabled - one null check is the whole cost
    }
    debug_ring_->count = 0;
    debug_ring_->overflowed = false;
}

void GuiContext::note_debug_ring(WidgetId id, const Rect& claimable) {
    if (debug_ring_ == nullptr) {
        return;  // the switch is the caller's gate; this is its own guard
    }
    DebugRing& ring = *debug_ring_;
    if (ring.count >= kMaxDebugRingEntries) {
        // Loud, once, and the frame runs on: a 512-widget frame loses
        // the tail of the picture rather than the frame. Growing the
        // table would put an allocation back inside the debug path,
        // which is the one thing the fixed capacity exists to prevent.
        ring.overflowed = true;
        if (!detail::debug_ring_full_warned) {
            detail::debug_ring_full_warned = true;
            core::warn("ui: gui debug overlay ring full - more than {} widget "
                       "hit-tests this frame; the rest are not recorded",
                       kMaxDebugRingEntries);
        }
        return;
    }

    DebugRingEntry& e = ring.entries[static_cast<std::size_t>(ring.count)];
    ++ring.count;
    e.id = id;
    e.rect = claimable;
    // The three live states, resolved through the public accessors over
    // EVERY pointer slot rather than through the fold's data: hot and
    // active are claims, and "any finger holds one" is the question the
    // overlay is asked, so a two-finger frame must not show whichever
    // finger happened to be slot zero. focused is not a claim at all -
    // it is the keyboard's resting hot, carried across frames.
    bool any_hot = false;
    bool any_active = false;
    const int count = std::min(pointer_count_, ws::input::InputFrame::kMaxPointers);
    for (int p = 0; p < count; ++p) {
        const ws::input::PointerId pointer = pointers_[static_cast<std::size_t>(p)].id;
        any_hot = any_hot || is_hot(id, pointer);
        any_active = any_active || is_active(id, pointer);
    }
    e.hot = any_hot;
    e.active = any_active;
    e.focused = focused_ == id;
}

DebugRingView GuiContext::debug_ring() const {
    // The window the header promises: null and zero for a frame that
    // recorded nothing - never enabled, or cleared at this frame's
    // begin_frame - so a consumer's loop is one null-capable pointer
    // walk rather than two kinds of empty.
    if (debug_ring_ == nullptr || debug_ring_->count <= 0) {
        return {};
    }
    return DebugRingView{debug_ring_->entries.data(), debug_ring_->count};
}

void draw_debug_overlay(GuiContext& gui, const ChromeTheme& theme) {
    // Nothing recorded and nothing to frame? Then the overlay is a
    // no-op and must not even move the layer: a host that calls this
    // every frame with recording off gets exactly the frame it had.
    const DebugRingView ring = gui.debug_ring();
    const Rect* const focus = gui.focused_bounds();
    const Rect* const clip = gui.current_hit_clip();
    if (ring.empty() && focus == nullptr && clip == nullptr) {
        return;
    }

    const Palette colors = overlay_palette(theme);

    // Above everything, through the gui's own layer scope: begin_layer
    // drives r2d::set_layer (the one layer concept), and Layer::toast is
    // the stratum that blocks nothing and is blocked by nothing - a
    // modal cannot cover the overlay that is being used to debug it.
    gui.begin_layer(Layer::toast);

    // The innermost live hit clip first: it is the boundary every entry
    // under it was intersected with, so it belongs UNDER the entries.
    if (clip != nullptr) {
        draw_rect_box(*clip, colors[4], theme.border_width);
    }

    for (const DebugRingEntry& entry : ring) {
        // Priority is the same transient-first order the widget faces
        // use, so the loudest state a row is in is the colour it wears:
        // owned press, then the keyboard's focus, then a live hover,
        // then an idle row.
        const std::uint32_t color = entry.active    ? colors[0]
                                    : entry.focused ? colors[1]
                                    : entry.hot     ? colors[2]
                                                    : colors[3];
        draw_rect_box(entry.rect, color, theme.border_width);
    }

    // The focus rect, last and thickest: it is the one boundary the
    // gui tracks that is NOT a hit-test, and the reason it lives here
    // rather than in the ring is that it belongs to the keyboard, not
    // to a widget row.
    if (focus != nullptr) {
        draw_rect_box(*focus, colors[1],
                      std::max(1.0f, theme.focus_ring_width + 1.0f));
    }

    gui.end_layer();
}

}  // namespace ws::ui::gui