#pragma once

// The semantic (accessibility) annotation layer: what every widget on
// screen IS, for a consumer that cannot see the pixels - a screen
// reader, an automation driver, a test asserting "the dialog offered
// OK and Cancel". Widgets already carry everything such a consumer
// needs (an id, bounds, a state, a label); this layer publishes it as a
// flat per-frame list instead of leaving it to be re-derived.
//
// TWO SWITCHES, BOTH OFF BY DEFAULT, and they are not redundant:
//
//   * WS_UI_SEMANTICS (the compile switch, below) decides whether the
//     EMISSION is compiled in at all. Off, a widget's annotation call
//     expands to `((void)0)` - no branch, no store, nothing to measure,
//     which is the whole point of a compile flag: an app that does not
//     ship an a11y consumer pays literally zero for the layer. It is a
//     BUILD-WIDE switch: every TU in one build must agree, the way any
//     ABI-relevant definition does, because the emission sites live in
//     the gui archive the app links.
//
//   * set_semantics_enabled (the runtime switch, on GuiContext) decides
//     whether a context that HAS the machinery compiled in publishes
//     this frame. It lets one app drive the gui twice - a context that
//     annotates for the screen reader, one that does not - and lets an
//     app flip annotation on for a screenshot or a test run.
//
// The storage is lazy: a context that never enables it holds a null
// pointer and nothing else, so turning the compile switch off costs no
// memory either. The table is 512 nodes of inline storage in ONE
// allocation taken at the first enable - never per frame - so an
// annotation frame allocates nothing, the same rule the widget set
// rides.
//
// WHAT THIS LAYER IS NOT. It is not a platform adapter: Windows UIA,
// Android's AccessibilityNodeProvider and AT-SPI are separate platform
// TUs that READ this list and re-publish it (T14). This header is
// deliberately platform-free - value types and one flat list, no COM,
// no JNI, no window - which is what keeps `test_ui_semantics` linkable
// headless and the workspace rule intact (nothing third-party or
// platform-side ever appears under libs/ui/include/).
//
// BORROW RULES. label and value are BORROWED `const char*`s: the
// widget's own label pointer and its own buffer, valid at least until
// the next begin_frame (a consumer reads the frame's list inside that
// window, or copies what it needs). Bounds are the widget's plain,
// unclipped layout rect - the same rect layout handed it, NOT the
// hit-clipped bounds: a consumer that wants what the pointer can reach
// intersects with the hit clip itself. One node per widget call per
// frame is the caller's contract, and it holds because a widget's
// composed function runs once per frame; a widget that pushed twice
// under one id put two nodes in the tree, which is a bug in the widget,
// not something this layer deduplicates (a scan per push would make the
// layer quadratic in the row count for a mistake it cannot fix).

#include <ws/ui/gui/id_stack.hpp>  // WidgetId, kInvalidWidgetId
#include <ws/ui/gui/rect.hpp>

#include <array>
#include <cstdint>

// The compile switch. Default OFF: an app that ships no a11y consumer
// compiles the emission away and pays nothing. Define it to 1 for the
// whole build (a CMake target_compile_definitions on ws::ui, not a
// scattered #define in one TU) to turn the layer on. It guards ONLY the
// emission call sites - never a data member, never a signature - so a
// context's layout is identical either way and an app can link a
// library built one way against headers read either way.
#ifndef WS_UI_SEMANTICS
#define WS_UI_SEMANTICS 0
#endif

namespace ws::ui::gui {

// What a node IS, in the vocabulary a screen reader already speaks -
// the roles are the intersection of MSAA/UIA, ATK/AT-SPI and macOS's
// NSAccessibility, so one node maps onto every platform rather than
// onto one of them. `none` is the zero: a node with no role is one no
// widget emits and no adapter publishes.
//
// New roles are additive (append, never renumber): an adapter switches
// over them with a default that skips what it does not know, so a
// newer library publishing a newer role degrades to "an unnamed thing
// at this rect" rather than to a crash.
enum class Role {
    // 0: nothing to publish.
    none = 0,

    // --- interactive controls ------------------------------------------------
    button,        // a momentary action (also an icon-only button)
    check_box,     // a boolean toggle that keeps its own label
    radio_button,  // one choice of a set
    toggle_switch, // an on/off pill
    slider,        // a continuous value dragged along a track
    spin_box,      // a number typed or stepped
    drag_value,    // a number grabbed and dragged (no track to click)
    text_input,    // one editable line
    text_area,     // a multiline editor
    combo_box,     // a closed row that opens a list
    list_item,     // one row of a list (also a bare selectable)
    tree_item,     // one row of a tree
    tab,           // one tab of a strip
    menu_item,     // one row of an open menu
    link,          // a row that navigates

    // --- containers and regions ---------------------------------------------
    panel,         // a titled surface holding children
    scroll_view,   // a viewport whose content scrolls
    dialog,        // a blocking modal surface
    popup,         // a floating surface under the pointer
    menu,          // one open menu level (a bar's dropdown, a context root)
    tooltip,       // a transient hint
    table,         // a grid of rows and columns
    table_row,     // one row of a grid
    group,         // a visual grouping with no other role

    // --- passive and informational ------------------------------------------
    label,         // static text (the T13 focusable-label overload)
    separator,     // a dividing rule
    progress_bar,  // a determinate or busy indicator
    chart,         // a plotted data region
    status,        // the frame's status bar
    toast,         // a transient notification

    // The count, for a table-sized array a host may want to keep. Not a
    // role - never published.
    count,
};

// The node's state bits. A scoped enum with the bitwise operators a
// mask needs, so a call site ORs two bits without a cast and a reader
// asks `has(node.state, SemanticState::checked)` without unpacking the
// word. Every bit defaults clear, so an unannotated node means "a
// normal enabled widget".
enum class SemanticState : std::uint32_t {
    none = 0,
    focused = 1u << 0,    // the keyboard's hot is on this widget
    disabled = 1u << 1,   // inert this frame (a dead scope or its own flag)
    checked = 1u << 2,    // a check box / radio / toggle that is on
    selected = 1u << 3,   // a list row / tab / tree row that is picked
    expanded = 1u << 4,   // a disclosure or dropdown that is open
    readonly = 1u << 5,   // a text field that shows but does not take keys
    busy = 1u << 6,       // a progress bar with nothing determinate to show
};

constexpr SemanticState operator|(SemanticState a, SemanticState b) noexcept {
    return static_cast<SemanticState>(static_cast<std::uint32_t>(a) |
                                      static_cast<std::uint32_t>(b));
}

constexpr SemanticState operator|=(SemanticState& a, SemanticState b) noexcept {
    a = a | b;
    return a;
}

constexpr SemanticState operator&(SemanticState a, SemanticState b) noexcept {
    return static_cast<SemanticState>(static_cast<std::uint32_t>(a) &
                                      static_cast<std::uint32_t>(b));
}

// True when every bit of `bit` is set in `set` (a no-bit query is true
// of anything, which makes "is it checked" safe on a node that never
// carried the bit).
[[nodiscard]] constexpr bool has(SemanticState set, SemanticState bit) noexcept {
    return (set & bit) == bit;
}

// One published thing: what it is and how it stands, where it is, what
// it is called and what it holds. A value type - 48 bytes, ordered so
// the two 4-byte fields pack into one slot and no pointer of its own
// beyond the two borrowed strings - so a table of them is inline
// storage and an adapter walks it without touching anything else.
//
// Two assumptions ride on that size: `id` is the widget's WidgetId (8
// bytes of opaque stuffing - stable for a label within a frame, NOT
// across frames, which is why nothing here is a handle an adapter may
// cache), and `bounds` is the plain layout rect, clipped by nothing.
struct SemanticNode {
    Role role = Role::none;
    SemanticState state = SemanticState::none;
    WidgetId id = kInvalidWidgetId;
    Rect bounds{};
    // The widget's own label pointer, borrowed. Null for a node with no
    // name of its own (a table row's name is its cells; a group has no
    // name) - an adapter then publishes it unnamed rather than inventing
    // one. NOT cut at "##": a marker suffix is an id discipline, and the
    // reader that wants the display string calls label_display itself,
    // exactly as the painters do.
    const char* label = nullptr;
    // The widget's live value text, borrowed, when it has one (a text
    // field's buffer, a number field's edit buffer). Null when it does
    // not - a button, a check box, a slider in this layer carries no
    // textual value, and a numeric one that needs formatting to become
    // text would have to allocate, which the steady frame cannot.
    const char* value = nullptr;
};

// The per-frame table's capacity. Fixed like every gui table (the hit
// census, the focusables, the hover-only claims): a cap that degrades
// loudly - one warn per process - rather than allocating mid-frame. 512
// is the census's number, and it is comfortably past the widget count
// of any frame the gui has ever laid: a gallery page with a few dozen
// controls, an editor grid, a virtualized table that pushes only its
// visible rows.
inline constexpr int kMaxSemanticNodes = 512;

// The table itself: the nodes plus how many are live. `overflowed`
// records that a push was dropped, so a consumer can tell "this frame
// has 512 widgets" from "this frame has more than 512 and the rest were
// lost" without reading the log. Held behind one lazy allocation (see
// the header comment), which is why this is a named type rather than
// bare members on GuiContext: a null there means "never enabled".
struct SemanticFrame {
    std::array<SemanticNode, static_cast<std::size_t>(kMaxSemanticNodes)> nodes{};
    int count = 0;
    bool overflowed = false;
};

// A read-only window over a frame's nodes, handed out by
// GuiContext::semantics(). A pointer and a count rather than an
// iterator pair at the call site, because the consumer is a platform TU
// that wants to walk a flat table in one loop; `begin`/`end` make it
// range-for-able anyway. An empty frame is a null pointer and a zero
// count - never a dangling one.
struct SemanticView {
    const SemanticNode* nodes = nullptr;
    int count = 0;

    [[nodiscard]] const SemanticNode* begin() const { return nodes; }
    [[nodiscard]] const SemanticNode* end() const {
        return nodes + (count > 0 ? count : 0);
    }
    [[nodiscard]] bool empty() const { return count <= 0; }
    [[nodiscard]] const SemanticNode& operator[](int index) const {
        return nodes[static_cast<std::size_t>(index)];
    }
};

}  // namespace ws::ui::gui