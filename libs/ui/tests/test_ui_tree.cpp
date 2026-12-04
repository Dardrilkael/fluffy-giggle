// The visual hierarchy pass: selection is a full-row face as well as an
// accent edge, tree depth and disclosure geometry align, strong/regular
// typography separates branches from leaves, and the slider has a quiet
// pill rail with a state-aware rounded grip. The tree's small interaction
// contract rides the same headless suite.

#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <ws/ui/gui/gui_context.hpp>
#include <ws/ui/gui/layout_cursor.hpp>
#include <ws/ui/gui/theme.hpp>
#include <ws/ui/gui/widgets.hpp>
#include <ws/ui/renderer2d.hpp>

#include "ui_gui_stub.hpp"
#include "gui/widgets_detail.hpp"

#include <array>
#include <cmath>
#include <cstdint>
#include <utility>

namespace {

using ws::input::InputFrame;
using ws::ui::gui::ChromeTheme;
using ws::ui::gui::GuiContext;
using ws::ui::gui::kDefaultChrome;
using ws::ui::gui::Rect;
using ws::ui::gui::TreeNodeResult;
using ws::ui::gui::WidgetState;
namespace keys = ws::input::keys;

std::array<ws::ui::r2d::Font::Glyph, 96> font_glyphs() {
    std::array<ws::ui::r2d::Font::Glyph, 96> glyphs{};
    for (ws::ui::r2d::Font::Glyph& glyph : glyphs) {
        glyph.advance = 10.0f;
    }
    return glyphs;
}

InputFrame snap(float x = -100.0f, float y = -100.0f, bool pressed = false,
                bool released = false) {
    InputFrame frame;
    frame.mouse_x = x;
    frame.mouse_y = y;
    frame.mouse_present = true;
    frame.mouse_pressed[0] = pressed;
    frame.mouse_released[0] = released;
    return frame;
}

InputFrame key(int code, bool repeat = false) {
    InputFrame frame = snap();
    frame.key_down[static_cast<std::size_t>(code)] = true;
    if (repeat) {
        frame.key_repeated[static_cast<std::size_t>(code)] = true;
    } else {
        frame.key_pressed[static_cast<std::size_t>(code)] = true;
    }
    return frame;
}

}  // namespace

TEST_CASE("selectable: the selection face and accent share one traveler") {
    using namespace ws::ui::gui;
    auto& stub = ws::ui::gui_test::stub;
    const Rect rect{10.2f, 20.3f, 180.4f, 26.2f};
    SelectableResult result;
    result.state = WidgetState::Normal;

    stub.reset();
    selectable_draw(rect, result, kDefaultChrome, "picked", true);
    REQUIRE(stub.rounded_log.size() == 1);
    CHECK(stub.rounded_log[0].color == kDefaultChrome.control_bg);
    CHECK(stub.rounded_log[0].x == 10.0f);
    CHECK(stub.rounded_log[0].y == 20.0f);
    REQUIRE(stub.quad_log.size() == 2);  // accent + fontless label
    CHECK(stub.quad_log[0].width == 3.0f);
    CHECK(stub.quad_log[0].color == kDefaultChrome.control_on);

    // A hand-built UNSELECTED result snaps to no face, not to selected.
    stub.reset();
    selectable_draw(rect, result, kDefaultChrome, "bare", false);
    CHECK(stub.rounded == 0);
    CHECK(stub.quads == 1);

    for (const auto [state, face] : {
             std::pair{WidgetState::Hovered, kDefaultChrome.control_hovered},
             std::pair{WidgetState::Pressed, kDefaultChrome.control_pressed},
             std::pair{WidgetState::Disabled, kDefaultChrome.control_disabled}}) {
        result.state = state;
        stub.reset();
        selectable_draw(rect, result, kDefaultChrome, "picked", true);
        REQUIRE(stub.rounded_log.size() == 1);
        CHECK(stub.rounded_log[0].color == face);
    }

    // The focus ring has a quiet body to mask its center, not a flooded row.
    result.state = WidgetState::Normal;
    result.focused = true;
    stub.reset();
    selectable_draw(rect, result, kDefaultChrome, "focused", false);
    REQUIRE(stub.rounded_log.size() == 2);
    CHECK(stub.rounded_log.back().color == kDefaultChrome.control_bg);

    result.focused = false;
    result.selection_t = 0.5f;
    stub.reset();
    selectable_draw(rect, result, kDefaultChrome, "fading", true);
    REQUIRE(stub.rounded_log.size() == 1);
    CHECK(stub.rounded_log[0].color == fade_alpha(kDefaultChrome.control_bg, 0.5f));
    CHECK(stub.quad_log[0].color == fade_alpha(kDefaultChrome.control_on, 0.5f));
}

TEST_CASE("tree rows align depth, markers and branch typography") {
    using namespace ws::ui::gui;
    auto& stub = ws::ui::gui_test::stub;
    auto glyphs = font_glyphs();
    const ws::ui::r2d::Font regular(16.0f, 20.0f, glyphs.data(), 96);
    const ws::ui::r2d::Font strong(16.0f, 20.0f, glyphs.data(), 96);
    ChromeTheme theme = kDefaultChrome;
    theme.font = &regular;
    theme.font_strong = &strong;
    const Rect rect{10.2f, 20.3f, 220.0f, 26.0f};

    TreeNodeResult branch;
    branch.state = WidgetState::Normal;
    branch.depth = 2;
    branch.branch = true;
    branch.open = true;
    stub.reset();
    tree_node_draw(rect, branch, theme, "src");
    CHECK(stub.texts == 1);
    CHECK(stub.last_text_font == &strong);
    CHECK(stub.quads == 1);  // no icon in the synthetic font: marker fallback
    const float expected_x = rect.x + 2.0f * theme.control_height * 0.75f +
                             theme.control_height + theme.spacing;
    CHECK(stub.last_text_x == doctest::Approx(std::floor(expected_x + 0.5f)));
    CHECK(stub.quad_log[0].x < stub.last_text_x);

    // Leaves reserve the exact branch slot and keep the regular face.
    TreeNodeResult leaf = branch;
    leaf.branch = false;
    stub.reset();
    tree_node_draw(rect, leaf, theme, "main.cpp");
    CHECK(stub.last_text_font == &regular);
    CHECK(stub.last_text_x == doctest::Approx(std::floor(expected_x + 0.5f)));
    CHECK(stub.quads == 0);

    // The selected tree face is snapped, while its text is centered and
    // snapped independently just like every other stock label.
    leaf.selected = true;
    stub.reset();
    tree_node_draw(rect, leaf, theme, "main.cpp");
    REQUIRE(stub.rounded_log.size() == 1);
    CHECK(stub.rounded_log[0].x == 10.0f);
    CHECK(stub.rounded_log[0].color == theme.control_bg);
    CHECK(stub.last_text_x == doctest::Approx(std::floor(expected_x + 0.5f)));
}

TEST_CASE("collapsing headers use the strong face and control radius") {
    auto& stub = ws::ui::gui_test::stub;
    auto glyphs = font_glyphs();
    const ws::ui::r2d::Font regular(16.0f, 20.0f, glyphs.data(), 96);
    const ws::ui::r2d::Font strong(16.0f, 20.0f, glyphs.data(), 96);
    ws::ui::gui::ChromeTheme theme = kDefaultChrome;
    theme.font = &regular;
    theme.font_strong = &strong;
    theme.radius_control = 2.0f;

    stub.reset();
    ws::ui::gui::collapsing_header_draw(
        {0.2f, 0.3f, 180.0f, 28.0f}, {}, theme, "section", true);
    CHECK(stub.last_text_font == &strong);
    REQUIRE(stub.rounded_log.size() == 1);
    CHECK(stub.rounded_log[0].radius == 2.0f);
}

TEST_CASE("the slider rail is a snapped pill and its grip stays continuous") {
    using namespace ws::ui::gui;
    auto& stub = ws::ui::gui_test::stub;
    ChromeTheme theme = kDefaultChrome;
    const Rect rect{10.2f, 20.3f, 160.4f, 26.2f};
    SliderResult result;
    result.state = WidgetState::Normal;

    stub.reset();
    slider_draw(rect, result, theme, "value", 50.0f, 0.0f, 100.0f);
    REQUIRE(stub.rounded_log.size() == 3);  // rail, fill, grip
    const auto& rail = stub.rounded_log[0];
    const auto& fill = stub.rounded_log[1];
    const auto& grip = stub.rounded_log[2];
    CHECK(rail.height == doctest::Approx(5.0f));
    CHECK(rail.height < rect.height * 0.25f);
    CHECK(rail.x == 10.0f);
    CHECK(rail.y == 31.0f);
    CHECK(rail.radius == rail.height * 0.5f);
    CHECK(grip.width == theme.slider_handle_width);
    CHECK(grip.height > rail.height);
    CHECK(grip.height < rect.height);
    CHECK(grip.radius == grip.width * 0.5f);
    CHECK(grip.x == doctest::Approx(
                        rect.x + 0.5f * (rect.width - theme.slider_handle_width)));
    CHECK(fill.x + fill.width == doctest::Approx(grip.x + grip.width * 0.5f));
    CHECK(grip.color == theme.text);

    result.state = WidgetState::Hovered;
    stub.reset();
    slider_draw(rect, result, theme, "value", 50.0f, 0.0f, 100.0f);
    CHECK(stub.rounded_log.back().color == theme.accent_hover);
    result.state = WidgetState::Pressed;
    stub.reset();
    slider_draw(rect, result, theme, "value", 50.0f, 0.0f, 100.0f);
    CHECK(stub.rounded_log.back().color == theme.control_pressed);
    result.state = WidgetState::Disabled;
    stub.reset();
    slider_draw(rect, result, theme, "value", 50.0f, 0.0f, 100.0f);
    CHECK(stub.rounded_log.front().color == theme.control_disabled);
    CHECK(stub.rounded_log.back().color == dim(theme.text, theme.disabled_alpha));
}

TEST_CASE("tree activation toggles branches without owning selection") {
    using namespace ws::ui::gui;
    GuiContext gui;
    const WidgetId id = gui.ids().id("branch");
    const Rect rect{0.0f, 0.0f, 160.0f, 26.0f};
    bool open = false;

    gui.begin_frame(snap(40.0f, 12.0f, true, true));
    const TreeNodeResult clicked =
        tree_node_behavior(gui, id, rect, -4, false, &open);
    gui.end_frame();
    CHECK(clicked.clicked);
    CHECK(clicked.toggled);
    CHECK(clicked.depth == 0);
    CHECK(open);

    gui.begin_frame(key(keys::kEnter));
    gui.set_focus(id);
    const TreeNodeResult keyed =
        tree_node_behavior(gui, id, rect, 0, false, &open);
    gui.end_frame();
    CHECK(keyed.clicked);
    CHECK(keyed.toggled);
    CHECK(!open);

    // A leaf reports activation but has no expansion to write.
    gui.begin_frame(key(keys::kSpace));
    gui.set_focus(id);
    const TreeNodeResult leaf =
        tree_node_behavior(gui, id, rect, 0, false, nullptr);
    gui.end_frame();
    CHECK(leaf.clicked);
    CHECK(!leaf.toggled);
    CHECK(!leaf.branch);
}

TEST_CASE("tree horizontal repeats expand locally and never leak to navigation") {
    using namespace ws::ui::gui;
    GuiContext gui;
    const WidgetId id = gui.ids().id("branch");
    const Rect rect{0.0f, 0.0f, 160.0f, 26.0f};
    bool open = false;

    gui.begin_frame(key(keys::kRight, true));
    gui.set_focus(id);
    const TreeNodeResult opened =
        tree_node_behavior(gui, id, rect, 0, false, &open);
    CHECK(opened.toggled);
    CHECK(open);
    CHECK(!gui.key_pressed_or_repeated(keys::kRight));
    gui.end_frame();

    // At the open boundary Right is still owned and changes nothing.
    gui.begin_frame(key(keys::kRight, true));
    gui.set_focus(id);
    CHECK(!tree_node_behavior(gui, id, rect, 0, false, &open).toggled);
    CHECK(open);
    CHECK(!gui.key_pressed_or_repeated(keys::kRight));
    gui.end_frame();

    gui.begin_frame(key(keys::kLeft));
    gui.set_focus(id);
    CHECK(tree_node_behavior(gui, id, rect, 0, false, &open).toggled);
    CHECK(!open);
    CHECK(!gui.key_pressed_or_repeated(keys::kLeft));
    gui.end_frame();

    // Leaves have no horizontal meaning; the host may navigate instead.
    gui.begin_frame(key(keys::kRight));
    gui.set_focus(id);
    (void)tree_node_behavior(gui, id, rect, 0, false, nullptr);
    CHECK(gui.key_pressed_or_repeated(keys::kRight));
    gui.end_frame();

    // A disabled branch cannot be toggled by a pointer.
    gui.begin_frame(snap(40.0f, 12.0f, true, true));
    const TreeNodeResult dead =
        tree_node_behavior(gui, id, rect, 0, false, &open, true);
    gui.end_frame();
    CHECK(!dead.clicked);
    CHECK(!dead.toggled);
    CHECK(!open);
}
