// apps/circsim_editor - Arrange: align / distribute the working set.
//
// The pure cores (Editor::align_deltas / distribute_deltas) are driven
// with hand-made boxes; the applying half runs a real Editor over a
// real SchematicDocument so the contract that matters is proven end to
// end: ONE undo step, wires stay attached by reference and ortho, and
// undo puts every part (and every wire shape) back.

#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "../src/document.hpp"
#include "../src/editor.hpp"

#include <cmath>
#include <variant>
#include <vector>

#include <ws/settings/filesystem.hpp>

namespace {

using editor::Editor;
using editor::Selection;
using ws::circsim::Bounds;
using ws::circsim::Pos;

using Mode = Editor::AlignMode;
using Axis = Editor::DistributeAxis;

constexpr double kEps = 1e-9;

bool near(double a, double b) { return std::abs(a - b) < kEps; }

struct Bench {
    ws::settings::StdFileSystem fs;
    editor::SchematicDocument doc{std::string{}, fs};
    Editor ed;

    Bench() { ed.doc = &doc; }

    std::uint32_t add_resistor(const char* ref, Pos at) {
        ws::circsim::Part p =
            ws::circsim::Part::make("r", ref, "1k", at);
        p.id = doc.schem.alloc_id();
        doc.schem.parts_mut().push_back(p);
        return p.id;
    }

    void select(const std::vector<std::uint32_t>& ids) {
        ed.sel = {Selection::Kind::Part, ids.front()};
        ed.multi.clear();
        for (std::size_t i = 1; i < ids.size(); ++i) {
            ed.multi.push_back({Selection::Kind::Part, ids[i]});
        }
    }

    Pos pos(std::uint32_t id) const { return doc.schem.find_part(id)->pos; }
};

}  // namespace

// --- the pure cores --------------------------------------------------------

TEST_CASE("align: edges meet the set's extreme, centres meet the union") {
    const std::vector<Bounds> boxes = {
        {0.0, 0.0, 4.0, 2.0},    // x 0..4,  y 0..2
        {10.0, 5.0, 12.0, 9.0},  // x 10..12, y 5..9
        {3.0, 1.0, 7.0, 3.0},    // x 3..7,  y 1..3
    };
    auto d = Editor::align_deltas(boxes, Mode::Left, 0.0);
    CHECK(near(d[0].x, 0.0));
    CHECK(near(d[1].x, -10.0));
    CHECK(near(d[2].x, -3.0));
    CHECK(near(d[1].y, 0.0));  // a horizontal align never moves y

    d = Editor::align_deltas(boxes, Mode::Right, 0.0);
    CHECK(near(d[0].x, 8.0));
    CHECK(near(d[1].x, 0.0));
    CHECK(near(d[2].x, 5.0));

    d = Editor::align_deltas(boxes, Mode::Top, 0.0);
    CHECK(near(d[1].y, -5.0));
    CHECK(near(d[2].y, -1.0));
    CHECK(near(d[1].x, 0.0));

    d = Editor::align_deltas(boxes, Mode::Bottom, 0.0);
    CHECK(near(d[0].y, 7.0));
    CHECK(near(d[1].y, 0.0));

    // union x 0..12 -> centre 6; box 0 centre 2, box 1 centre 11.
    d = Editor::align_deltas(boxes, Mode::HCenter, 0.0);
    CHECK(near(d[0].x, 4.0));
    CHECK(near(d[1].x, -5.0));
    // union y 0..9 -> centre 4.5; box 2 centre 2.
    d = Editor::align_deltas(boxes, Mode::VCenter, 0.0);
    CHECK(near(d[2].y, 2.5));
}

TEST_CASE("align: deltas round to the snap grid and never go negative-zero") {
    const std::vector<Bounds> boxes = {{0.0, 0.0, 3.0, 1.0},
                                       {0.4, 0.0, 3.4, 1.0}};
    const auto d = Editor::align_deltas(boxes, Mode::Left, 1.0);
    CHECK(near(d[0].x, 0.0));
    CHECK(near(d[1].x, 0.0));  // -0.4 rounds to the nearest cell: 0
    CHECK(!std::signbit(d[1].x));
    const auto e = Editor::align_deltas(
        {{0.0, 0.0, 3.0, 1.0}, {2.6, 0.0, 5.6, 1.0}}, Mode::Left, 1.0);
    CHECK(near(e[1].x, -3.0));  // -2.6 -> -3
}

TEST_CASE("align: fewer than two boxes is a no-op") {
    CHECK(Editor::align_deltas({}, Mode::Left, 1.0).empty());
    const auto d = Editor::align_deltas({{1.0, 1.0, 2.0, 2.0}}, Mode::Right, 1.0);
    REQUIRE(d.size() == 1u);
    CHECK(near(d[0].x, 0.0));
    CHECK(near(d[0].y, 0.0));
}

TEST_CASE("distribute: equal gaps, outer two fixed, input order irrelevant") {
    // widths 2, 4, 2 inside x 0..20: gap = (20 - 8) / 2 = 6.
    const std::vector<Bounds> boxes = {
        {18.0, 0.0, 20.0, 1.0},  // last (given first)
        {0.0, 0.0, 2.0, 1.0},    // first
        {5.0, 0.0, 9.0, 1.0},    // middle, off-centre
    };
    const auto d = Editor::distribute_deltas(boxes, Axis::Horizontal, 0.0);
    CHECK(near(d[0].x, 0.0));
    CHECK(near(d[1].x, 0.0));
    CHECK(near(d[2].x, 3.0));  // wants min x 8 (2 + gap 6): 5 -> 8
    CHECK(near(d[2].y, 0.0));

    const std::vector<Bounds> col = {
        {0.0, 0.0, 1.0, 2.0}, {0.0, 3.0, 1.0, 5.0}, {0.0, 20.0, 1.0, 22.0}};
    const auto v = Editor::distribute_deltas(col, Axis::Vertical, 0.0);
    CHECK(near(v[1].y, 7.0));  // gap (22 - 6) / 2 = 8: min y 10
    CHECK(near(v[1].x, 0.0));
}

TEST_CASE("distribute: overlapping boxes fall back to equal centre spacing") {
    // Centres 3 / 4 / 7 (already in centre order). Widths 6 + 2 + 6 = 14
    // exceed the span 0..10: a negative gap, so the middle box goes to
    // the midpoint of the outer centres (5): min x 4.
    const std::vector<Bounds> boxes = {
        {0.0, 0.0, 6.0, 1.0}, {3.0, 0.0, 5.0, 1.0}, {4.0, 0.0, 10.0, 1.0}};
    const auto d = Editor::distribute_deltas(boxes, Axis::Horizontal, 0.0);
    CHECK(near(d[0].x, 0.0));
    CHECK(near(d[2].x, 0.0));
    CHECK(near(d[1].x, 1.0));
}

TEST_CASE("distribute: needs three; two or fewer never move") {
    const auto d = Editor::distribute_deltas(
        {{0.0, 0.0, 1.0, 1.0}, {5.0, 0.0, 6.0, 1.0}}, Axis::Horizontal, 1.0);
    for (const Pos& p : d) {
        CHECK(near(p.x, 0.0));
        CHECK(near(p.y, 0.0));
    }
}

// --- applying it -------------------------------------------------------------

TEST_CASE("align_selection moves the parts as ONE undo step and undo restores") {
    Bench b;
    const auto r1 = b.add_resistor("R1", {0.0, 0.0});
    const auto r2 = b.add_resistor("R2", {10.0, 6.0});
    const auto r3 = b.add_resistor("R3", {20.0, -4.0});
    b.select({r1, r2, r3});

    const std::size_t before = b.doc.undo().undo_count();
    const std::size_t moved = b.ed.align_selection(Mode::Top);
    CHECK(moved == 2u);  // R3 sets the top edge; R1 and R2 move
    CHECK(b.doc.undo().undo_count() == before + 1u);
    // Same symbol, same box: after the align all three share one y,
    // and x never changed.
    CHECK(near(b.pos(r1).y, b.pos(r3).y));
    CHECK(near(b.pos(r2).y, b.pos(r3).y));
    CHECK(near(b.pos(r1).x, 0.0));
    CHECK(near(b.pos(r2).x, 10.0));
    CHECK(near(b.pos(r3).x, 20.0));

    (void)b.doc.undo().undo();
    CHECK(near(b.pos(r1).y, 0.0));
    CHECK(near(b.pos(r2).y, 6.0));
    CHECK(near(b.pos(r3).y, -4.0));
    (void)b.doc.undo().redo();
    CHECK(near(b.pos(r2).y, b.pos(r3).y));
}

TEST_CASE("align on an aligned set pushes nothing") {
    Bench b;
    const auto r1 = b.add_resistor("R1", {0.0, 3.0});
    const auto r2 = b.add_resistor("R2", {8.0, 3.0});
    b.select({r1, r2});
    const std::size_t before = b.doc.undo().undo_count();
    CHECK(b.ed.align_selection(Mode::Top) == 0u);
    CHECK(b.ed.align_selection(Mode::VCenter) == 0u);
    CHECK(b.doc.undo().undo_count() == before);
}

TEST_CASE("a single part, or no selection, has nothing to align") {
    Bench b;
    const auto r1 = b.add_resistor("R1", {0.0, 0.0});
    CHECK(b.ed.align_selection(Mode::Left) == 0u);  // nothing selected
    b.select({r1});
    CHECK(b.ed.align_selection(Mode::Left) == 0u);
    CHECK(b.ed.distribute_selection(Axis::Horizontal) == 0u);
}

TEST_CASE("distribute_selection spaces three parts evenly, one undo step") {
    Bench b;
    const auto r1 = b.add_resistor("R1", {0.0, 0.0});
    const auto r2 = b.add_resistor("R2", {4.0, 0.0});
    const auto r3 = b.add_resistor("R3", {30.0, 0.0});
    b.select({r1, r2, r3});
    const std::size_t before = b.doc.undo().undo_count();
    CHECK(b.ed.distribute_selection(Axis::Horizontal) == 1u);
    CHECK(b.doc.undo().undo_count() == before + 1u);
    CHECK(near(b.pos(r1).x, 0.0));
    CHECK(near(b.pos(r3).x, 30.0));
    CHECK(near(b.pos(r2).x, 15.0));  // equal gaps between equal boxes
    (void)b.doc.undo().undo();
    CHECK(near(b.pos(r2).x, 4.0));
}

TEST_CASE("wires stay attached and orthogonal through an align") {
    Bench b;
    const auto r1 = b.add_resistor("R1", {0.0, 0.0});
    const auto r2 = b.add_resistor("R2", {10.0, 5.0});
    // A wire from R1's pin 1 to R2's pin 0.
    ws::circsim::Wire w;
    w.id = b.doc.schem.alloc_id();
    w.a = ws::circsim::PinRef{r1, 1u};
    w.b = ws::circsim::PinRef{r2, 0u};
    w.ortho = true;
    b.doc.schem.wires_mut().push_back(w);
    b.select({r1, r2});

    CHECK(b.ed.align_selection(Mode::Top) == 1u);
    CHECK(near(b.pos(r2).y, b.pos(r1).y));

    REQUIRE(b.doc.schem.wires().size() == 1u);
    const ws::circsim::Wire& after = b.doc.schem.wires().front();
    const auto* pa = std::get_if<ws::circsim::PinRef>(&after.a);
    const auto* pb = std::get_if<ws::circsim::PinRef>(&after.b);
    REQUIRE(pa != nullptr);
    REQUIRE(pb != nullptr);
    CHECK(pa->part == r1);
    CHECK(pb->part == r2);
    // Every leg of the re-routed path is axis-aligned.
    const std::vector<Pos> path = b.ed.wire_path(after);
    REQUIRE(path.size() >= 2u);
    for (std::size_t i = 1; i < path.size(); ++i) {
        const bool horiz = near(path[i].y, path[i - 1].y);
        const bool vert = near(path[i].x, path[i - 1].x);
        CHECK((horiz || vert));
    }

    (void)b.doc.undo().undo();
    CHECK(near(b.pos(r2).y, 5.0));
    CHECK(b.doc.schem.wires().size() == 1u);
}

TEST_CASE("wires in the selection are not members; junctions are") {
    Bench b;
    const auto r1 = b.add_resistor("R1", {0.0, 0.0});
    ws::circsim::Junction j;
    j.id = b.doc.schem.alloc_id();
    j.pos = {7.0, 9.0};
    b.doc.schem.junctions_mut().push_back(j);
    ws::circsim::Wire w;
    w.id = b.doc.schem.alloc_id();
    w.a = ws::circsim::PinRef{r1, 1u};
    w.b = ws::circsim::JunctionRef{j.id};
    w.ortho = true;
    b.doc.schem.wires_mut().push_back(w);

    b.ed.sel = {Selection::Kind::Part, r1};
    b.ed.multi = {{Selection::Kind::Junction, j.id},
                  {Selection::Kind::Wire, w.id}};
    CHECK(b.ed.arrange_members().size() == 2u);  // part + junction
    CHECK(b.ed.align_selection(Mode::Left) == 1u);
    // The junction (a point box at x = 7) meets the part's left edge,
    // rounded to the grid cell; its y is untouched.
    const double left = b.ed.part_bounds(r1)->min_x;
    CHECK(near(b.doc.schem.find_junction(j.id)->pos.x,
               7.0 + std::round(left - 7.0)));
    CHECK(near(b.doc.schem.find_junction(j.id)->pos.y, 9.0));
}
