// ws::ui::gui widget functions, one family per file (src/gui/CLAUDE.md):
// the semantic annotation layer's out-of-line halves (T7). Three things
// live here - the two switches' storage, the push, and the per-frame
// clear begin_frame calls - and none of them is a widget. The types are
// public (semantics.hpp, a value-type header with no context and no
// draw); the emission call sites are the private note_semantic helper in
// widgets_detail.hpp, macro-gated so an app that ships no a11y consumer
// compiles them away.
//
// NOTHING HERE IS MACRO-GATED. The emission is what the compile switch
// removes (that is the part a frame pays for); this machinery is a
// switch, a null check and an early-out that a disabled context never
// walks, kept always-compiled so the gate can test it without a
// reconfigure and so an app linking a library built one way still gets
// the same GuiContext either way.

#include "gui.h"  // the detail seam: the overflow warn flag

#include <ws/core/log.hpp>  // core::warn, the cap's one report

#include <ws/ui/gui/gui_context.hpp>

#include <memory>

namespace ws::ui::gui {

namespace detail {

// The table's capacity overflow, reported once per process: defined
// here (the owning TU), externed by gui.h, re-armed by reset_warn_once
// - the same seam the id, panel, toast, menu, tab, flow and atom caps
// ride. A 513th node in one frame has nowhere to go: the table is one
// fixed allocation, and growing it per frame is the allocation the
// layer exists to avoid. The drop is named, and the frame's
// `overflowed` bit carries it to the consumer - a screen reader losing
// the tail of a 512-widget frame is bad, one silently losing it is
// worse.
bool semantic_overflow_warned = false;

}  // namespace detail

void GuiContext::set_semantics_enabled(bool on) {
    semantics_enabled_ = on;
    if (on) {
        // The one allocation, taken HERE rather than on a frame's first
        // push: a steady frame must never allocate, so the table is paid
        // for at the moment the caller asks for annotation. Once only -
        // a later enable finds the table still standing, because an
        // enable/disable cycle (a test, a screenshot toggle) is not a
        // reason to churn 24 KB.
        if (!semantics_) {
            semantics_ = std::make_unique<SemanticFrame>();
        }
        // A frame opened while disabled published nothing; the next one
        // starts from an empty list, exactly as a fresh context would.
        semantics_->count = 0;
        semantics_->overflowed = false;
    }
}

bool GuiContext::semantics_enabled() const { return semantics_enabled_; }

int GuiContext::push_semantic(Role role, WidgetId id, const Rect& bounds,
                              const char* label, SemanticState state,
                              const char* value) {
    // The two cheap exits, in the order they hit: off publishes
    // nothing, full publishes nothing more. Both are one compare.
    if (!semantics_enabled_ || semantics_ == nullptr) {
        return -1;
    }
    SemanticFrame& frame = *semantics_;
    if (frame.count >= kMaxSemanticNodes) {
        frame.overflowed = true;
        if (!detail::semantic_overflow_warned) {
            detail::semantic_overflow_warned = true;
            core::warn("ui: gui semantic node table full at {} - a frame's "
                       "extra widgets publish nothing",
                       kMaxSemanticNodes);
        }
        return -1;
    }
    const int index = frame.count;
    SemanticNode& node = frame.nodes[static_cast<std::size_t>(index)];
    // Recorded, not aliased: the node copies the caller's two borrowed
    // pointers, so the table stays valid while whatever they point into
    // lives, and a widget rebuilding its label next frame simply
    // publishes a different pointer.
    node.role = role;
    node.id = id;
    node.bounds = bounds;
    node.label = label;
    node.value = value;
    node.state = state;
    ++frame.count;
    return index;
}

SemanticView GuiContext::semantics() const {
    // The window the header promises: null and zero for a frame that
    // published nothing - never enabled, or cleared at this frame's
    // begin_frame. The standing table is the context's, not the frame's,
    // so the empty window collapsing to null costs an adapter one null
    // check rather than one count check, and the pointer a consumer does
    // get is always into a frame that has nodes in it.
    if (semantics_ == nullptr || semantics_->count <= 0) {
        return {};
    }
    return SemanticView{semantics_->nodes.data(), semantics_->count};
}

// The per-frame clear, called from begin_frame beside every other
// table's reset. Out of line here rather than inline in the header so
// the header keeps no knowledge of the frame's shape, and macro-free so
// a build with the emission compiled out still clears (the machinery is
// always there; it is only the widgets' pushes that a compile switch
// can remove).
void GuiContext::clear_semantics_for_frame() {
    if (semantics_ == nullptr) {
        return;  // never annotated: no table, nothing to clear
    }
    semantics_->count = 0;
    semantics_->overflowed = false;
}

}  // namespace ws::ui::gui