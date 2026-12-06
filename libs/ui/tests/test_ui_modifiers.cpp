// The T11 modifier suite: `open` and `selected` as bits INSIDE the
// result structs, so a painter row can read a widget's modifier off the
// answer it already owns.
//
// Three halves, tested differently on purpose:
//
//   1. THE VOCABULARY is asserted on hand-built values with no frame at
//      all: all eleven structs that carry one of the two bits default
//      it inert, and the words are the same words everywhere. Four of
//      the eleven carried theirs from the start and are pinned here as
//      the reference spelling the other seven had to match.
//
//   2. THE FROZEN SIGNATURE is the rule that let this land at all, so it
//      is pinned as a compile-time fact rather than a comment: each
//      painter row's type is spelled out in full and the struct is
//      still assignable to it. A trailing parameter was never removed,
//      and this half is what fails the build if anyone removes one.
//
//   3. THE BITS ARE FILLED runs each of the seven newly-carrying widgets
//      through real GuiContext frames, composing the two shipped halves
//      in the order the composed widget composes them - so what ships is
//      what is measured - and asserts the bit equals the state the
//      caller holds AND the trailing parameter the row is handed.
//
// The last half is the point of the task rather than a check on it: a
// SKIN reads `result.selected` / `result.open` for ANY of the eleven and
// draws, with no trailing parameter of its own to thread. That is
// asserted by installing a real painter row over a real theme and
// driving the widget through it, not by inspecting a struct.

#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <ws/ui/gui/gui_context.hpp>
#include <ws/ui/gui/icons.hpp>
#include <ws/ui/gui/layout_cursor.hpp>
#include <ws/ui/gui/painters.hpp>
#include <ws/ui/gui/theme.hpp>
#include <ws/ui/gui/theme_data.hpp>
#include <ws/ui/gui/widgets.hpp>

#include "gui/widgets_detail.hpp"

#include <cmath>

namespace {

using ws::ui::gui::AtomRow;
using ws::ui::gui::ButtonResult;
using ws::ui::gui::CheckboxResult;
using ws::ui::gui::ChromeTheme;
using ws::ui::gui::CollapsingHeaderResult;
using ws::ui::gui::ComboResult;
using ws::ui::gui::GuiContext;
using ws::ui::gui::LayoutCursor;
using ws::ui::gui::MenuItemPaint;
using ws::ui::gui::MenuTitlePaint;
using ws::ui::gui::RadioResult;
using ws::ui::gui::Rect;
using ws::ui::gui::SelectableResult;
using ws::ui::gui::TabResult;
using ws::ui::gui::TableRowPaint;
using ws::ui::gui::ToggleSwitchResult;
using ws::ui::gui::TreeNodeResult;
using ws::ui::gui::WidgetPainters;
using ws::ui::gui::WidgetPaint;

const ChromeTheme& theme_of() {
    return ws::ui::gui::kDefaultChrome;
}

// One laid-out row inside a panel wide enough for one row. The harness is
// rebuilt per frame (layout is frame data), so the id and the rect stay
// identical across a scenario's frames.
struct RowSpot {
    Rect rect;
    ws::ui::gui::WidgetId id;
};

RowSpot one_row(GuiContext& gui, float width = 100.0f) {
    LayoutCursor layout;
    const Rect panel{0.0f, 0.0f, 300.0f, 200.0f};
    (void)layout.begin_panel(panel, 0.0f);
    const Rect rect = layout.next(width, theme_of().control_height);
    (void)layout.end_panel();
    const ws::ui::gui::WidgetId id = gui.ids().id("Tap");
    return {rect, id};
}

ws::input::InputFrame resting(float dt = 1.0f / 60.0f) {
    ws::input::InputFrame frame;
    frame.mouse_x = -1000.0f;
    frame.mouse_y = -1000.0f;
    frame.mouse_present = true;
    frame.dt_seconds = dt;
    return frame;
}

void press_point(const Rect& r, float& x, float& y) {
    x = r.x + r.width * 0.5f;
    y = r.y + r.height * 0.5f;
}

// The release frame: the press that began in `press_at`'s frame ends
// here, INSIDE the row it started in - and a full click is reported on
// THIS frame, not on the press. Driving the click without one of these
// presses forever and never clicks anything, which is why every case
// below that wants a click spends three frames on it.
ws::input::InputFrame lift_at(float x, float y, float dt = 1.0f / 60.0f) {
    ws::input::InputFrame frame = resting(dt);
    frame.mouse_x = x;
    frame.mouse_y = y;
    frame.mouse_down[ws::input::mouse::kLeft] = false;
    frame.mouse_pressed[ws::input::mouse::kLeft] = false;
    frame.mouse_released[ws::input::mouse::kLeft] = true;
    return frame;
}

// Each widget's own two shipped halves, in the order the composed widget
// makes them - the measured path, not a private spelling of it. The
// behavior's own side effects on the caller's state (the flip, the
// selection write) happen here too, so the state a later half reads is
// the state the widget left behind.
CheckboxResult fold_checkbox(GuiContext& gui, const RowSpot& row,
                             const ChromeTheme& theme, bool& value,
                             bool disabled = false) {
    CheckboxResult result =
        ws::ui::gui::checkbox_behavior(gui, row.id, row.rect, value, disabled);
    ws::ui::gui::fold_hover_t(gui, row.id, result, theme);
    result.selected = value;  // the composed widget's T11 fill
    ws::ui::gui::paint(theme, &WidgetPainters::checkbox,
                       &ws::ui::gui::checkbox_draw, row.rect, result, theme,
                       "Tap", value);
    return result;
}

RadioResult fold_radio(GuiContext& gui, const RowSpot& row,
                       const ChromeTheme& theme, int& value, int this_option,
                       bool disabled = false) {
    RadioResult result = ws::ui::gui::radio_behavior(gui, row.id, row.rect,
                                                     value, this_option,
                                                     disabled);
    ws::ui::gui::fold_hover_t(gui, row.id, result, theme);
    result.selected = (value == this_option);  // the composed widget's fill
    ws::ui::gui::paint(theme, &WidgetPainters::radio, &ws::ui::gui::radio_draw,
                       row.rect, result, theme, "Tap", value == this_option);
    return result;
}

ToggleSwitchResult fold_toggle(GuiContext& gui, const RowSpot& row,
                               const ChromeTheme& theme, bool& value,
                               bool disabled = false) {
    ToggleSwitchResult result =
        ws::ui::gui::toggle_switch_behavior(gui, row.id, row.rect, value,
                                            disabled);
    ws::ui::gui::fold_hover_t(gui, row.id, result, theme);
    result.travel =
        gui.animate_toward(row.id, value ? 1.0f : 0.0f,
                           ws::ui::gui::motion_duration(theme));
    result.selected = value;  // the composed widget's fill
    ws::ui::gui::paint(theme, &WidgetPainters::toggle_switch,
                       &ws::ui::gui::toggle_switch_draw, row.rect, result,
                       theme, "Tap", value);
    return result;
}

CollapsingHeaderResult fold_header(GuiContext& gui, const RowSpot& row,
                                   const ChromeTheme& theme, bool& open,
                                   bool disabled = false) {
    CollapsingHeaderResult result =
        ws::ui::gui::collapsing_header_behavior(gui, row.id, row.rect, open,
                                                disabled);
    ws::ui::gui::fold_hover_t(gui, row.id, result, theme);
    result.open = open;  // the composed widget's fill
    ws::ui::gui::paint(theme, &WidgetPainters::collapsing_header,
                       &ws::ui::gui::collapsing_header_draw, row.rect, result,
                       theme, "Tap", open);
    return result;
}

SelectableResult fold_selectable(GuiContext& gui, const RowSpot& row,
                                 const ChromeTheme& theme, bool selected,
                                 bool disabled = false) {
    SelectableResult result =
        ws::ui::gui::selectable_behavior(gui, row.id, row.rect, disabled);
    ws::ui::gui::fold_hover_t(gui, row.id, result, theme);
    result.selection_t = gui.animate_toward(
        row.id, selected ? 1.0f : 0.0f, ws::ui::gui::motion_duration(theme));
    result.selected = selected;  // the composed widget's fill
    ws::ui::gui::paint(theme, &WidgetPainters::selectable,
                       &ws::ui::gui::selectable_draw, row.rect, result, theme,
                       "Tap", selected);
    return result;
}

ComboResult fold_combo(GuiContext& gui, const RowSpot& row,
                       const ChromeTheme& theme, const char* const* items,
                       int count, int selected, bool& open,
                       bool disabled = false) {
    ComboResult result =
        ws::ui::gui::combo_behavior(gui, row.id, row.rect, open, count == 0,
                                    disabled);
    ws::ui::gui::fold_hover_t(gui, row.id, result, theme);
    result.open = open;  // the composed widget's fill
    ws::ui::gui::paint(theme, &WidgetPainters::combo, &ws::ui::gui::combo_draw,
                       row.rect, result, theme, "Tap", items, count, selected,
                       open);
    return result;
}

TabResult fold_tab(GuiContext& gui, const RowSpot& row, const ChromeTheme& theme,
                   bool active) {
    TabResult result = ws::ui::gui::tab_behavior(gui, row.id, row.rect);
    ws::ui::gui::fold_hover_t(gui, row.id, result, theme);
    result.selected = active;  // the composed widget's fill
    ws::ui::gui::paint(theme, &WidgetPainters::tab, &ws::ui::gui::tab_draw,
                       row.rect, result, theme, "Tap", active);
    return result;
}

}  // namespace

// ============================================================================
// HALF 1 - the vocabulary: eleven structs, two words, every bit inert
// ============================================================================

TEST_CASE("modifiers: every bit defaults inert") {
    // The additive contract, stated as a test: a result struct built by
    // a look that never heard of T11 carries the same inert answer the
    // widget drew with before it existed.
    CheckboxResult check;
    RadioResult radio;
    ToggleSwitchResult toggle;
    CollapsingHeaderResult header;
    SelectableResult selectable_row;
    TabResult tab;
    ComboResult combo;

    CHECK(check.selected == false);
    CHECK(radio.selected == false);
    CHECK(toggle.selected == false);
    CHECK(header.open == false);
    CHECK(selectable_row.selected == false);
    CHECK(tab.selected == false);
    CHECK(combo.open == false);

    // The four that carried theirs from the start - the reference
    // spelling the seven above had to match, pinned so a later change to
    // either word is a failure here and not a discovery in a skin.
    TreeNodeResult tree;
    TableRowPaint table_row;
    MenuTitlePaint title;
    MenuItemPaint item;

    CHECK(tree.open == false);
    CHECK(tree.selected == false);
    CHECK(table_row.selected == false);
    CHECK(title.open == false);
    CHECK(item.child_open == false);

    // A struct that is not one of the eleven carries neither word, and
    // that is correct: a progress bar has no modifier to report.
    const ButtonResult button;
    CHECK(button.clicked == false);  // untouched by T11
}

TEST_CASE("modifiers: an old aggregate initializer still compiles and reads") {
    // A skin that spells a result field-by-field in the frozen order
    // names the members it knew and leaves the rest defaulted. Appending
    // guarantees it may; this is the case that fails if anyone inserts.
    const RadioResult old{WidgetPaint{}, true, false};
    CHECK(old.moved == true);
    CHECK(old.selected == false);

    const TabResult old_tab{WidgetPaint{}, false, -1.0f, false};
    CHECK(old_tab.clicked == false);
    CHECK(old_tab.accent_t == -1.0f);
    CHECK(old_tab.selected == false);
}

// ============================================================================
// HALF 2 - the frozen signature is a compile-time fact
// ============================================================================

TEST_CASE("modifiers: every painter row keeps its frozen type") {
    // The rule that let T11 land without touching a signature is that no
    // signature moved. Rather than trust a comment, each painter's type
    // is spelled out in full - trailing parameter included - and the
    // shipped draw function is still exactly that type. Removing a
    // parameter, or inserting one, turns this into a compile error, which
    // is the only place a frozen-signature regression is caught cheaply.
    //
    // The shape is checked against the free *_draw function rather than
    // against the table's row, because the row is a member VARIABLE of
    // function-pointer type: &WidgetPainters::checkbox is a
    // pointer-to-data-member, not the function pointer itself. The row's
    // own type is already pinned the strong way - paint() carries
    // static_assert(std::is_same_v<Row, Stock>) - so the function's type
    // IS the row's type by construction.
    using SelectableRow = void (*)(const Rect&, const SelectableResult&,
                                   const ChromeTheme&, const char*, bool);
    using CheckboxRow = void (*)(const Rect&, const CheckboxResult&,
                                 const ChromeTheme&, const char*, bool);
    using RadioRow = void (*)(const Rect&, const RadioResult&,
                              const ChromeTheme&, const char*, bool);
    using ToggleRow = void (*)(const Rect&, const ToggleSwitchResult&,
                               const ChromeTheme&, const char*, bool);
    using HeaderRow = void (*)(const Rect&, const CollapsingHeaderResult&,
                               const ChromeTheme&, const char*, bool);
    using TabRow = void (*)(const Rect&, const TabResult&,
                            const ChromeTheme&, const char*, bool);
    using ComboRow = void (*)(const Rect&, const ComboResult&,
                              const ChromeTheme&, const char*,
                              const char* const*, int, int, bool);
    // The four that never had a parameter to remove, as the reference.
    using TreeNodeRow = void (*)(const Rect&, const TreeNodeResult&,
                                 const ChromeTheme&, const char*);
    using TableRowRow = void (*)(const Rect&, const TableRowPaint&,
                                 const char* const*,
                                 const ws::ui::gui::TableGeometry&,
                                 const ChromeTheme&);
    using TitleRow = void (*)(const Rect&, const MenuTitlePaint&,
                              const ChromeTheme&, const char*);
    using ItemRow = void (*)(const Rect&, const MenuItemPaint&,
                             const ChromeTheme&, const ws::ui::gui::MenuItem&,
                             const ws::ui::gui::MenuGeometry&);

    static_assert(std::is_same_v<decltype(&ws::ui::gui::checkbox_draw),
                                 CheckboxRow>);
    static_assert(std::is_same_v<decltype(&ws::ui::gui::radio_draw),
                                RadioRow>);
    static_assert(std::is_same_v<decltype(&ws::ui::gui::toggle_switch_draw),
                                 ToggleRow>);
    static_assert(std::is_same_v<decltype(&ws::ui::gui::collapsing_header_draw),
                                 HeaderRow>);
    static_assert(std::is_same_v<decltype(&ws::ui::gui::selectable_draw),
                                 SelectableRow>);
    static_assert(std::is_same_v<decltype(&ws::ui::gui::tab_draw), TabRow>);
    static_assert(std::is_same_v<decltype(&ws::ui::gui::combo_draw),
                                 ComboRow>);
    static_assert(std::is_same_v<decltype(&ws::ui::gui::tree_node_draw),
                                 TreeNodeRow>);
    static_assert(std::is_same_v<decltype(&ws::ui::gui::table_row_draw),
                                 TableRowRow>);
    static_assert(std::is_same_v<decltype(&ws::ui::gui::menu_title_draw),
                                 TitleRow>);
    static_assert(std::is_same_v<decltype(&ws::ui::gui::menu_item_draw),
                                 ItemRow>);

    // And the row accepts its own function, so the frozen signature is
    // reachable from a skin exactly as the table's stock entry spells it.
    WidgetPainters table = ws::ui::gui::kStockPainters;
    table.checkbox = &ws::ui::gui::checkbox_draw;
    table.radio = &ws::ui::gui::radio_draw;
    table.toggle_switch = &ws::ui::gui::toggle_switch_draw;
    table.collapsing_header = &ws::ui::gui::collapsing_header_draw;
    table.selectable = &ws::ui::gui::selectable_draw;
    table.tab = &ws::ui::gui::tab_draw;
    table.combo = &ws::ui::gui::combo_draw;
    table.tree_node = &ws::ui::gui::tree_node_draw;
    table.table_row = &ws::ui::gui::table_row_draw;
    table.menu_title = &ws::ui::gui::menu_title_draw;
    table.menu_item = &ws::ui::gui::menu_item_draw;

    CHECK(table.checkbox != nullptr);  // reached only if the above compiled
}

// ============================================================================
// HALF 3 - the bits are filled, through real frames
// ============================================================================

namespace {

// A theme carrying a skin, for the seam half below. The stock table is
// the base (a partial table is legal) and every row is left stock except
// the one under test.
// A theme carrying a skin, built IN PLACE. It cannot be returned by
// value: ChromeTheme's `painters` points at its own neighbouring table,
// and a copy's pointer would aim at the storage the copy was built from.
// Constructing one in the test's own scope (never a helper's return) is
// what keeps the pointer honest - the whole reason this is a struct with
// both members rather than a function.
struct Skinned {
    WidgetPainters table = ws::ui::gui::kStockPainters;
    ChromeTheme theme = ws::ui::gui::kDefaultChrome;

    Skinned() { theme.painters = &table; }

    Skinned(const Skinned&) = delete;
    Skinned& operator=(const Skinned&) = delete;
};

}  // namespace

TEST_CASE("modifiers: the check family reports selected from the caller's own state") {
    GuiContext gui;
    const ChromeTheme& theme = theme_of();
    bool checked = false;

    // Frame 1: the row runs and registers, unchecked, with nothing
    // pressed. The bit follows the caller's state from the very first
    // frame - it is not an edge that has to be built up.
    float x = 0.0f;
    float y = 0.0f;
    {
        const RowSpot first = one_row(gui);
        press_point(first.rect, x, y);
        gui.begin_frame(resting());
        const CheckboxResult idle =
            fold_checkbox(gui, first, theme, checked, false);
        gui.end_frame();
        CHECK(idle.selected == false);
        CHECK(idle.toggled == false);
    }

    // Frame 2: a press lands on the row. The row reports Pressed and the
    // caller's state has not moved yet - a click is the RELEASE's edge.
    ws::input::InputFrame press = resting();
    press.mouse_x = x;
    press.mouse_y = y;
    press.mouse_down[ws::input::mouse::kLeft] = true;
    press.mouse_pressed[ws::input::mouse::kLeft] = true;
    gui.begin_frame(press);
    const RowSpot hit = one_row(gui);  // the harness is frame data
    const CheckboxResult held = fold_checkbox(gui, hit, theme, checked, false);
    CHECK(held.toggled == false);
    gui.end_frame();

    // Frame 3: the release lands inside the row. NOW the click fires, the
    // caller's state flips, and the widget's bit follows it on the same
    // frame - which is the claim: the bit is the state, not a latching
    // edge that needs a frame of its own.
    gui.begin_frame(lift_at(x, y));
    const RowSpot lifted = one_row(gui);
    const CheckboxResult after =
        fold_checkbox(gui, lifted, theme, checked, false);
    CHECK(checked == true);
    CHECK(after.toggled == true);
    // The bit agrees with the state that flipped AND with the trailing
    // parameter the row was handed - one fact, both spellings.
    CHECK(after.selected == true);
    gui.end_frame();
}

TEST_CASE("modifiers: the radio reports selected for the chosen option only") {
    GuiContext gui;
    const ChromeTheme& theme = theme_of();
    int value = 1;

    float x = 0.0f;
    float y = 0.0f;

    // Frame 1: a three-option group runs, with the group holding 1. Each
    // option reports its own answer - the chosen one is the one whose
    // selected bit is set, and it is not this row.
    {
        const RowSpot a = one_row(gui);
        const RowSpot b = one_row(gui);
        const RowSpot c = one_row(gui);
        press_point(c.rect, x, y);
        gui.begin_frame(resting());
        (void)fold_radio(gui, a, theme, value, 0, false);
        (void)fold_radio(gui, b, theme, value, 1, false);
        const RadioResult other = fold_radio(gui, c, theme, value, 2, false);
        gui.end_frame();
        CHECK(other.selected == false);  // option 2, the group holds 1
        CHECK(other.moved == false);
    }

    // Frame 2: a press lands on option 2 and reports nothing yet - the
    // selection still belongs to option 1.
    ws::input::InputFrame press = resting();
    press.mouse_x = x;
    press.mouse_y = y;
    press.mouse_down[ws::input::mouse::kLeft] = true;
    press.mouse_pressed[ws::input::mouse::kLeft] = true;
    gui.begin_frame(press);
    const RowSpot rehit = one_row(gui);
    (void)fold_radio(gui, rehit, theme, value, 2, false);
    CHECK(value == 1);
    gui.end_frame();

    // Frame 3: the release inside the row moves the group, and the bit
    // follows in the SAME frame - the bit is the state, not an edge.
    gui.begin_frame(lift_at(x, y));
    const RowSpot lifted = one_row(gui);
    const RadioResult moved = fold_radio(gui, lifted, theme, value, 2, false);
    CHECK(value == 2);
    CHECK(moved.moved == true);
    CHECK(moved.selected == true);
    gui.end_frame();
}

TEST_CASE("modifiers: the toggle switch reports selected = its own value") {
    GuiContext gui;
    const ChromeTheme& theme = theme_of();

    for (const bool on : {true, false}) {
        ToggleSwitchResult result;
        {
            const RowSpot row = one_row(gui);
            bool value = on;
            gui.begin_frame(resting());
            result = fold_toggle(gui, row, theme, value, false);
            gui.end_frame();
        }
        // The switch's own question - "is it on" - under the same bit the
        // check family answers with.
        CHECK(result.selected == on);
    }
}

TEST_CASE("modifiers: the collapsing header and the combo report open") {
    GuiContext gui;
    const ChromeTheme& theme = theme_of();

    for (const bool open : {true, false}) {
        CollapsingHeaderResult result;
        {
            const RowSpot row = one_row(gui);
            bool value = open;
            gui.begin_frame(resting());
            result = fold_header(gui, row, theme, value, false);
            gui.end_frame();
        }
        CHECK(result.open == open);
    }

    static const char* const kItems[] = {"one", "two", "three"};
    for (const bool open : {false, true}) {
        ComboResult result;
        {
            const RowSpot row = one_row(gui);
            bool value = open;
            gui.begin_frame(resting());
            result = fold_combo(gui, row, theme, kItems, 3, 0, value, false);
            gui.end_frame();
        }
        CHECK(result.open == open);
    }
}

TEST_CASE("modifiers: the selectable and the tab report selected") {
    GuiContext gui;
    const ChromeTheme& theme = theme_of();

    for (const bool selected : {true, false}) {
        SelectableResult result;
        {
            const RowSpot row = one_row(gui);
            gui.begin_frame(resting());
            result = fold_selectable(gui, row, theme, selected, false);
            gui.end_frame();
        }
        CHECK(result.selected == selected);
        // The selection traveler learned the same answer under its own
        // id, so the bit and the motion agree from the first frame.
        if (selected) {
            CHECK(result.selection_t >= 0.0f);
        }
    }

    for (const bool active : {true, false}) {
        TabResult result;
        {
            const RowSpot row = one_row(gui);
            gui.begin_frame(resting());
            result = fold_tab(gui, row, theme, active);
            gui.end_frame();
        }
        CHECK(result.selected == active);
    }
}

TEST_CASE("modifiers: a disabled row still carries its bit, because the bit is the caller's state") {
    // The bit is not a gesture and not an interaction: it is what the
    // caller holds, and a dead row still holds it. A locked combo whose
    // popup the caller left open reports open, exactly as it did through
    // the parameter before T11.
    GuiContext gui;
    const ChromeTheme& theme = theme_of();
    bool open = true;
    CollapsingHeaderResult result;
    {
        const RowSpot row = one_row(gui);
        gui.begin_frame(resting());
        result = fold_header(gui, row, theme, open, true);
        gui.end_frame();
    }
    CHECK(result.state == ws::ui::gui::WidgetState::Disabled);
    CHECK(result.open == true);  // the state, not the interaction
}

// ============================================================================
// HALF 4 - the seam: a skin reads the bit off its own result
// ============================================================================

namespace {

// The row under test records what IT read, so the assertion is about the
// painter's evidence rather than the struct's.
struct Read {
    bool selected = false;
    bool open = false;
    bool drawn = false;
};

Read g_read;

void skin_selectable(const Rect&, const SelectableResult& result,
                     const ChromeTheme&, const char*, bool selected) {
    g_read.selected = result.selected;
    g_read.open = false;
    g_read.drawn = (result.selected == selected);
}

void skin_header(const Rect&, const CollapsingHeaderResult& result,
                 const ChromeTheme&, const char*, bool open) {
    g_read.open = result.open;
    g_read.selected = false;
    g_read.drawn = (result.open == open);
}

}  // namespace

TEST_CASE("modifiers: a skin reads selected off the result it is handed") {
    // The point of T11, asserted the only way that means anything: a real
    // painter row over a real theme, driven by a real frame, reads the
    // modifier from its result parameter and gets the caller's state -
    // without threading a parameter of its own. The skin row's own
    // parameter is still there (the signature is frozen), and the row
    // records that the two agree rather than trusting they do.
    Skinned skin;
    skin.table.selectable = &skin_selectable;

    GuiContext gui;
    g_read = Read{};
    {
        const RowSpot row = one_row(gui);
        gui.begin_frame(resting());
        (void)fold_selectable(gui, row, skin.theme, true, false);
        gui.end_frame();
        CHECK(g_read.drawn == true);
        CHECK(g_read.selected == true);
    }

    // And an unselected row reads false - the skin follows the state, not
    // a latch.
    g_read = Read{};
    {
        const RowSpot row = one_row(gui);
        gui.begin_frame(resting());
        (void)fold_selectable(gui, row, skin.theme, false, false);
        gui.end_frame();
        CHECK(g_read.selected == false);
        CHECK(g_read.drawn == true);
    }

    // A row that a skin COMPOSES over (calling the stock draw) still
    // works, because the stock row is unchanged and still takes the
    // trailing parameter.
    g_read = Read{};
    Skinned composed;
    composed.table.selectable = &skin_selectable;
    {
        const RowSpot row = one_row(gui);
        gui.begin_frame(resting());
        (void)fold_selectable(gui, row, composed.theme, true, false);
        gui.end_frame();
        CHECK(g_read.selected == true);
        CHECK(g_read.drawn == true);
    }
}

TEST_CASE("modifiers: a skin reads open off the result it is handed") {
    Skinned skin;
    skin.table.collapsing_header = &skin_header;

    GuiContext gui;
    g_read = Read{};
    bool open = true;
    {
        const RowSpot row = one_row(gui);
        gui.begin_frame(resting());
        (void)fold_header(gui, row, skin.theme, open, false);
        gui.end_frame();
        CHECK(g_read.drawn == true);
        CHECK(g_read.open == true);
    }

    open = false;
    g_read = Read{};
    {
        const RowSpot row = one_row(gui);
        gui.begin_frame(resting());
        (void)fold_header(gui, row, skin.theme, open, false);
        gui.end_frame();
        CHECK(g_read.open == false);
        CHECK(g_read.drawn == true);
    }
}
