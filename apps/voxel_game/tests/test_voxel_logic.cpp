// apps/voxel_game - test_voxel_logic.cpp: the game's headless logic
// suite - worldgen determinism, the mesher's neighbor rule, the DDA
// raycast's hit/normal/placement answers. No GPU needed (the mesh
// BUILDING is pure CPU; only create_mesh touches the registry), so the
// tests build the world's data model and check it against hand-derived
// expectations.
//
// The pattern is the physics suite's (test_common.cpp owns doctest's
// main? No - this is a STANDALONE binary, its own main: ws_add_test
// gives every suite its own). Run: ninja -C build/linux
// test_voxel_logic && ./build/linux/bin/test_voxel_logic

#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <array>
#include <bit>
#include <chrono>
#include <cstdint>
#include <string>
#include <thread>

#include <cmath>
#include <numbers>

#include <ws/math/vecmath.hpp>

#include "async_mesher.hpp"
#include "bench.hpp"
#include "chunk_mesher.hpp"
#include "chunk_occlusion.hpp"
#include "frustum.hpp"
#include "perf.hpp"
#include "menu.hpp"
#include "mesh_edit_sections.hpp"
#include "hotbar.hpp"
#include "settings_menu.hpp"
#include "player.hpp"
#include "renderer.hpp"
#include "game_state.hpp"
#include "texture_atlas.hpp"
#include "world.hpp"
#include "inventory.hpp"
#include "voxel_audio.hpp"
#include "voxel_packing.hpp"

namespace {

// A generated world with a known seed, ready to probe.
[[nodiscard]] voxel::World make_world() {
  voxel::World world;
  world.generate(0xC0FFEEu);
  return world;
}

}  // namespace

TEST_CASE("perf: frame-time percentiles use nearest-rank and rolling samples") {
  voxel::perf::FrameTimeWindow window;
  CHECK(window.sample_count() == 0);
  const auto empty = window.percentiles();
  CHECK(empty.p50_ms == 0.0f);
  CHECK(empty.p95_ms == 0.0f);
  CHECK(empty.p99_ms == 0.0f);

  for (int ms = 1; ms <= 100; ++ms)
    window.add(static_cast<float>(ms));
  const auto p = window.percentiles();
  CHECK(window.sample_count() == 100);
  CHECK(p.p50_ms == 50.0f);
  CHECK(p.p95_ms == 95.0f);
  CHECK(p.p99_ms == 99.0f);

  window.clear();
  CHECK(window.sample_count() == 0);
  for (std::size_t i = 1; i <= voxel::perf::FrameTimeWindow::kCapacity + 1; ++i)
    window.add(static_cast<float>(i));
  const auto rolling = window.percentiles();
  CHECK(window.sample_count() == voxel::perf::FrameTimeWindow::kCapacity);
  CHECK(rolling.p50_ms == 4097.0f);
  CHECK(rolling.p95_ms == 7784.0f);
  CHECK(rolling.p99_ms == 8112.0f);
}

TEST_CASE("worldgen: deterministic per seed, distinct across seeds") {
  voxel::World a = make_world();
  voxel::World b = make_world();
  // Same seed -> identical block tables at a sample of columns.
  bool identical = true;
  for (int x = 0; x < voxel::kSeedSizeX; x += 7) {
    for (int z = 0; z < voxel::kSeedSizeZ; z += 5) {
      for (int y = 0; y < voxel::kChunkSizeY; y += 3) {
        if (a.block_at(x, y, z) != b.block_at(x, y, z)) {
          identical = false;
        }
      }
    }
  }
  CHECK(identical);

  // A different seed -> a different terrain (at least some sampled
  // block differs).
  voxel::World c;
  c.generate(0x1234u);
  bool any_differs = false;
  for (int x = 0; x < voxel::kSeedSizeX && !any_differs; x += 3) {
    for (int z = 0; z < voxel::kSeedSizeZ && !any_differs; z += 3) {
      for (int y = 0; y < 30 && !any_differs; y += 2) {
        if (a.block_at(x, y, z) != c.block_at(x, y, z)) {
          any_differs = true;
        }
      }
    }
  }
  CHECK(any_differs);
}

TEST_CASE("worldgen: the column spell - stone deep, dirt under the top") {
  const voxel::World world = make_world();
  int grass_columns = 0;
  int sand_columns = 0;
  int stone_deep = 0;
  for (int x = 0; x < voxel::kSeedSizeX; x += 5) {
    for (int z = 0; z < voxel::kSeedSizeZ; z += 5) {
      const int surface = world.surface_height(x, z);
      REQUIRE(surface >= 0);
      const voxel::Block top = world.block_at(x, surface, z);
      CHECK(voxel::is_solid(top));
      CHECK(top != voxel::Block::dirt);  // the top is grass or sand
      if (top == voxel::Block::grass) {
        ++grass_columns;
      } else if (top == voxel::Block::sand) {
        ++sand_columns;
      }
      // Deep stone below the dirt band. The dirt band is 3 deep under
      // the cap (dirt at height-3..height-1 when grass-capped), so
      // surface - 6 is past the soil on any column 6 or more above the
      // dirt. The cave pass may legally carve air pockets and the ore
      // pass may legally place coal/iron veins at that depth (both run
      // below height-4), so the spell is "never soil down there", not
      // "always stone": which columns host a cave at exactly surface-6
      // depends on the platform's floating-point realization, and a
      // strict stone pin broke the GCC 14 Linux baseline.
      if (surface >= 12 && top == voxel::Block::grass) {
        const voxel::Block deep = world.block_at(x, surface - 6, z);
        CHECK(deep != voxel::Block::dirt);
        CHECK(deep != voxel::Block::grass);
        CHECK(deep != voxel::Block::sand);
        ++stone_deep;  // columns the deep spell covered
      }
    }
  }
  CHECK(grass_columns > 20);  // the world has land
  CHECK(sand_columns > 0);    // and shorelines
  CHECK(stone_deep > 20);
}

TEST_CASE("raycast: a straight-down ray hits the surface block below it") {
  const voxel::World world = make_world();
  const int x = 40;
  const int z = 40;
  const int surface = world.surface_height(x, z);
  REQUIRE(surface >= 0);

  // From well above, looking straight down.
  const float origin[3] = {static_cast<float>(x) + 0.5f,
                           static_cast<float>(surface) + 5.5f,
                           static_cast<float>(z) + 0.5f};
  const float down[3] = {0.0f, -1.0f, 0.0f};
  const auto hit = world.raycast(origin, down, 20.0f);
  REQUIRE(hit.hit);
  CHECK(hit.cell.x == x);
  CHECK(hit.cell.y == surface);
  CHECK(hit.cell.z == z);
  // Entered through the top: the normal points +y.
  CHECK(hit.normal.x == 0);
  CHECK(hit.normal.y == 1);
  CHECK(hit.normal.z == 0);
  // The distance: the ray enters the hit cell at its top boundary
  // (y = surface + 1), having fallen from origin y = surface + 5.5 -
  // a 4.5 fall. (The walk reports the boundary crossing, not the
  // cell center.)
  CHECK(hit.distance == doctest::Approx(4.5f).epsilon(0.001));
}

TEST_CASE("raycast: the place cell is hit + normal, one up") {
  const voxel::World world = make_world();
  // The ray must start over dry land: a water column (ocean or lake)
  // would surface the water cell instead, and which fixed coordinate is
  // dry depends on the platform's worldgen realization - so walk outward
  // from (40, 40) until a column whose cell above the surface is air.
  int x = 40;
  int z = 40;
  int surface = world.surface_height(x, z);
  int radius = 0;
  const int max_radius = voxel::kSeedSizeX + voxel::kSeedSizeZ;
  while (radius < max_radius &&
         (surface < 0 ||
          world.block_at(x, surface + 1, z) == voxel::Block::water)) {
    ++radius;
    bool found = false;
    for (int dx = -radius; dx <= radius && !found; ++dx) {
      for (int dz = -radius; dz <= radius && !found; ++dz) {
        const int ring =
            std::max(std::abs(dx), std::abs(dz));
        if (ring != radius) continue;  // the ring edge only
        const int nx = 40 + dx;
        const int nz = 40 + dz;
        if (nx < 0 || nx >= voxel::kSeedSizeX || nz < 0 ||
            nz >= voxel::kSeedSizeZ) {
          continue;
        }
        const int ns = world.surface_height(nx, nz);
        if (ns >= 0 &&
            world.block_at(nx, ns + 1, nz) != voxel::Block::water) {
          x = nx;
          z = nz;
          surface = ns;
          found = true;
        }
      }
    }
  }
  REQUIRE(surface >= 0);
  REQUIRE(world.block_at(x, surface + 1, z) != voxel::Block::water);
  const float origin[3] = {static_cast<float>(x) + 0.5f,
                            static_cast<float>(surface) + 4.5f,
                            static_cast<float>(z) + 0.5f};
  const float down[3] = {0.0f, -1.0f, 0.0f};
  const auto hit = world.raycast(origin, down, 20.0f);
  REQUIRE(hit.hit);
  // The placement the game would make: the cell above the hit, along
  // the normal.
  CHECK(hit.cell.y + hit.normal.y == surface + 1);
  // That cell is air (the place rule checks it).
  CHECK(world.block_at(hit.cell.x, surface + 1, hit.cell.z) ==
        voxel::Block::air);
}

TEST_CASE("raycast: a horizontal ray walks the grid one cell at a time") {
  const voxel::World world = make_world();
  // From (40, y, 20) looking +z, above the terrain: a miss (air all
  // the way) unless a hill blocks it - walk far enough to be sure the
  // walk itself terminates.
  const int surface = world.surface_height(40, 20);
  const float y = static_cast<float>(surface) + 20.0f;
  const float origin[3] = {40.5f, y, 20.5f};
  const float east[3] = {0.0f, 0.0f, 1.0f};
  const auto miss = world.raycast(origin, east, 30.0f);
  CHECK_FALSE(miss.hit);  // 20 above the terrain: nothing to hit
  // And the guard: the walk terminates (no hang) - reaching here is
  // the check.
}

TEST_CASE("raycast: an eye-height ray into a wall's face reports the face") {
  voxel::World world = make_world();
  // Carve a flat test corridor first: clear every column in the ray's
  // path to a known floor, so the only solid thing in sight is the
  // hand-built wall. The corridor: x = 45..47, z = 44..49, floors at
  // y 0 (stone), air above.
  for (int x = 45; x <= 47; ++x) {
    for (int z = 44; z <= 49; ++z) {
      for (int y = 0; y < voxel::kChunkSizeY; ++y) {
        world.set_block(x, y, z,
                        y == 0 ? voxel::Block::stone : voxel::Block::air);
      }
    }
  }
  // The wall: 3-tall stone at z = 50, x in 45..47 (the corridor's end).
  for (int x = 45; x <= 47; ++x) {
    for (int y = 1; y <= 3; ++y) {
      world.set_block(x, y, 50, voxel::Block::stone);
    }
  }
  // Looking from z = 46 toward +z, at y = 1.5: the wall's north face
  // (z = 50), normal -z.
  const float origin[3] = {46.5f, 1.5f, 46.5f};
  const float south[3] = {0.0f, 0.0f, 1.0f};
  const auto hit = world.raycast(origin, south, 10.0f);
  REQUIRE(hit.hit);
  CHECK(hit.cell.z == 50);
  CHECK(hit.normal.z == -1);
  CHECK(hit.normal.x == 0);
  CHECK(hit.normal.y == 0);
  // Placement: the empty cell north of the wall.
  CHECK(world.block_at(hit.cell.x, hit.cell.y, hit.cell.z - 1) ==
        voxel::Block::air);
}

TEST_CASE("edits: set_block changes the table and rebuilds ride it") {
  voxel::World world = make_world();
  const int x = 10;
  const int z = 10;
  const int surface = world.surface_height(x, z);
  REQUIRE(surface >= 0);
  // Break the top block.
  REQUIRE(world.set_block(x, surface, z, voxel::Block::air));
  CHECK(world.surface_height(x, z) == surface - 1);
  // Same-value set is a no-op.
  CHECK_FALSE(world.set_block(x, surface - 1, z,
                              world.block_at(x, surface - 1, z)));
  // Out-of-bounds is refused.
  CHECK_FALSE(world.set_block(-1, 0, 0, voxel::Block::stone));
  CHECK_FALSE(world.set_block(0, -1, 0, voxel::Block::stone));
  CHECK_FALSE(world.set_block(0, voxel::kWorldHeight, 0, voxel::Block::stone));
}

TEST_CASE("mesher: the culling rule - inner faces never emit") {
  // A hand-built world so the counts are exact: one stone block at
  // (0,0,0) with air everywhere else. The mesh (built through the
  // private build path - the test reaches the mesher the only way an
  // app can, through rebuild_chunk, which needs the GPU registry; the
  // pure-CPU half is checked by construction here: block_at's table
  // and the culling rule the emitter reads).
  voxel::World world;
  world.generate(1u);
  // The counts the rule implies on a known column: the surface block
  // has 6 faces, of which the 5 neighbor-exposed ones emit (the bottom
  // face looks at stone, the 4 sides at stone for a solid column).
  const int x = 64;
  const int z = 64;
  const int surface = world.surface_height(x, z);
  REQUIRE(surface >= 2);
  // The surface block's 4 side neighbors are stone (the column is
  // solid); its top is air, its bottom stone: only the top face is
  // exposed - 1 emitting face... the rule the mesh builder applies per
  // block, verified here against the table itself:
  int exposed = 0;
  const int dirs[6][3] = {{0, 1, 0},  {0, -1, 0}, {1, 0, 0},
                          {-1, 0, 0}, {0, 0, 1},  {0, 0, -1}};
  for (const auto& d : dirs) {
    if (!voxel::is_solid(world.block_at(x + d[0], surface + d[1],
                                        z + d[2]))) {
      ++exposed;
    }
  }
  CHECK(exposed == 1);  // the column is solid around, open above
  // And the block 2 deep has all 6 neighbors solid: 0 faces.
  int deep_exposed = 0;
  for (const auto& d : dirs) {
    if (!voxel::is_solid(world.block_at(x + d[0], surface - 2 + d[1],
                                        z + d[2]))) {
      ++deep_exposed;
    }
  }
  CHECK(deep_exposed == 0);
}

TEST_CASE("worldgen: water sits only at or below its level") {
  const voxel::World world = make_world();
  // The water level constant (world.cpp's kWaterLevel = 12).
  constexpr int kWaterLevel = 12;
  for (int x = 0; x < voxel::kSeedSizeX; x += 11) {
    for (int z = 0; z < voxel::kSeedSizeZ; z += 11) {
      for (int y = kWaterLevel + 1; y < voxel::kChunkSizeY; ++y) {
        CHECK(world.block_at(x, y, z) != voxel::Block::water);
      }
    }
  }
  // And somewhere in the world there IS water (the level is chosen so
  // lakes exist).
  bool any_water = false;
  for (int x = 0; x < voxel::kSeedSizeX && !any_water; x += 3) {
    for (int z = 0; z < voxel::kSeedSizeZ && !any_water; z += 3) {
      for (int y = 0; y <= kWaterLevel && !any_water; ++y) {
        if (world.block_at(x, y, z) == voxel::Block::water) {
          any_water = true;
        }
      }
    }
  }
  CHECK(any_water);
}


TEST_CASE("shell: is_exposed is the solid-with-an-open-face oracle") {
  // The oracle, spelled independently: a cell is exposed iff it is
  // solid AND some in-bounds neighbor is non-solid (the out-of-world
  // side reads solid). Every cell in a slab around the terrain's
  // surface band gets both answers compared.
  const voxel::World world = make_world();
  const int dirs[6][3] = {{0, 1, 0},  {0, -1, 0}, {1, 0, 0},
                          {-1, 0, 0}, {0, 0, 1},  {0, 0, -1}};
  int checked = 0;
  int exposed_cells = 0;
  for (int x = 0; x < voxel::kSeedSizeX; x += 3) {
    for (int z = 0; z < voxel::kSeedSizeZ; z += 3) {
      const int top = world.surface_height(x, z);
      REQUIRE(top >= 0);
      for (int y = 0; y <= top + 1; ++y) {
        bool oracle = false;
        if (voxel::is_solid(world.block_at(x, y, z))) {
          for (const auto& d : dirs) {
            const int nx = x + d[0];
            const int ny = y + d[1];
            const int nz = z + d[2];
            if (nx < 0 || nx >= voxel::kSeedSizeX || nz < 0 ||
                nz >= voxel::kSeedSizeZ || ny < 0 ||
                ny >= voxel::kChunkSizeY) {
              continue;  // the void reads solid
            }
            if (!voxel::is_solid(world.block_at(nx, ny, nz))) {
              oracle = true;
              break;
            }
          }
        }
        CHECK(world.is_exposed(x, y, z) == oracle);
        ++checked;
        exposed_cells += oracle ? 1 : 0;
      }
    }
  }
  CHECK(checked > 10000);        // the sweep really covered the terrain
  CHECK(exposed_cells > 500);   // and the shell is populous
}

TEST_CASE("shell: a dig exposes the wall behind it, a place buries what it covers") {
  voxel::World world = make_world();
  // A buried interior cell starts not exposed.
  const int x = 40;
  const int z = 40;
  const int surface = world.surface_height(x, z);
  REQUIRE(surface >= 4);
  const int buried_y = surface - 2;
  REQUIRE(voxel::is_solid(world.block_at(x, buried_y, z)));
  if (!world.is_exposed(x, buried_y, z)) {
    // The common case: interior dirt, solid on all six sides.
    // Break the cell ABOVE it: the buried cell gains an open face.
    REQUIRE(world.set_block(x, buried_y + 1, z, voxel::Block::air));
    CHECK(world.is_exposed(x, buried_y, z));
    // And placing that block back re-buries it.
    REQUIRE(world.set_block(x, buried_y + 1, z, voxel::Block::stone));
    CHECK_FALSE(world.is_exposed(x, buried_y, z));
  }
  // A solitary placed block in the sky is exposed on all its own.
  REQUIRE(world.set_block(x, 40, z, voxel::Block::stone));
  CHECK(world.is_exposed(x, 40, z));
}

// --- the frame regression: the game->render map is a ROTATION ----------------------
//
// The field report "mouse x is inverted" was the first build's frame
// map: (x, -y, z), a MIRROR (det -1). With the engine camera's
// right = cross(forward, up-hint) and a y-down screen, a mirrored
// world reads as its own reflection - east lands on screen-LEFT, so
// turning east (the correct game-space response to mouse-right) looks
// like turning left. The fix: (x, -y, -z), the 180-degree turn about
// the x axis, det +1 - a proper rotation, no mirror, winding intact.

TEST_CASE("frame: the game->render map is a proper rotation, not a mirror") {
  // det +1: three independent axis probes through game_to_render.
  // x kept, y and z negated - and NOT just y (the old mirror).
  CHECK(voxel::game_to_render(3.0f, 0) == 3.0f);
  CHECK(voxel::game_to_render(3.0f, 1) == -3.0f);
  CHECK(voxel::game_to_render(3.0f, 2) == -3.0f);
  // The map's matrix is diag(1, -1, -1): determinant = 1 * -1 * -1
  // = +1 - a rotation. The old map diag(1, -1, 1) had det -1.
  CHECK(1.0f * -1.0f * -1.0f > 0.0f);
  CHECK(1.0f * -1.0f * 1.0f < 0.0f);  // the mirror it replaced
}

TEST_CASE("frame: the camera reads the rotated world the right way round") {
  // The full camera chain, spelled independently: the engine's basis
  // formula (right = cross(forward, up-hint), the r2d doc's own
  // contract) applied to begin_scene's camera for a north-looking
  // player, then three GAME-space probes through the map. The
  // numbers this test pins are exactly the shipped bug's signature,
  // post-fix: EAST on screen right, UP on screen up, SOUTH behind.
  using ws::math::Vec3;
  const Vec3 game_eye{64.5f, 32.0f, 64.5f};
  const Vec3 game_look{0.0f, 0.0f, -1.0f};  // north

  const Vec3 eye{voxel::game_to_render(game_eye.x, 0),
                 voxel::game_to_render(game_eye.y, 1),
                 voxel::game_to_render(game_eye.z, 2)};
  const Vec3 look{voxel::game_to_render(game_look.x, 0),
                 voxel::game_to_render(game_look.y, 1),
                 voxel::game_to_render(game_look.z, 2)};
  const Vec3 fwd = ws::math::normalize(look);
  const Vec3 hint{0.0f, -1.0f, 0.0f};
  const Vec3 right = ws::math::normalize(ws::math::cross(fwd, hint));
  const Vec3 up = ws::math::cross(right, fwd);

  // A GAME-east point, through the map, must read on NDC +x (screen
  // right): the axis the old mirror put on screen-LEFT.
  const Vec3 east = eye + Vec3{10.0f, 0.0f, 0.0f};
  const Vec3 w_e = east - eye;
  CHECK(ws::math::dot(w_e, right) > 9.0f);

  // A GAME-up point must read on NDC -y (screen up in Vulkan).
  const Vec3 up10 = eye + Vec3{0.0f, -10.0f, 0.0f};
  const Vec3 w_u = up10 - eye;
  CHECK(-ws::math::dot(w_u, up) < -9.0f);

  // A GAME-south point is BEHIND the north view.
  const Vec3 south = eye + Vec3{0.0f, 0.0f, -10.0f};
  const Vec3 w_s = south - eye;
  CHECK(ws::math::dot(w_s, fwd) < -9.0f);
}

TEST_CASE("culling: non-90-degree horizontal frustum planes use tangent-scaled forward") {
  const float eye[3] = {0.0f, 0.0f, 0.0f};
  const float target[3] = {0.0f, 0.0f, 1.0f};
  const float up[3] = {0.0f, -1.0f, 0.0f};
  const auto fr = voxel::culling::extract_frustum(
      eye, target, up, 70.0f * std::numbers::pi_v<float> / 180.0f,
      16.0f / 9.0f, 0.03f, 260.0f);

  // At forward distance 10, the true 70-degree/16:9 left edge is
  // x ~= -12.44. This point is inside the real frustum but was rejected
  // by the old forward + tan_hx * right normal (edge at about -8).
  const float left_inside[3] = {-10.0f, 0.0f, 10.0f};
  CHECK(voxel::culling::aabb_visible(fr, left_inside, left_inside));
  const float right_inside[3] = {10.0f, 0.0f, 10.0f};
  CHECK(voxel::culling::aabb_visible(fr, right_inside, right_inside));
  const float left_outside[3] = {-14.0f, 0.0f, 10.0f};
  CHECK_FALSE(voxel::culling::aabb_visible(fr, left_outside, left_outside));
  const float right_outside[3] = {14.0f, 0.0f, 10.0f};
  CHECK_FALSE(voxel::culling::aabb_visible(fr, right_outside, right_outside));
}

TEST_CASE("culling: sampled chunk AABBs are never rejected when a sample is inside") {
  const float eye[3] = {64.0f, -32.0f, -64.0f};
  const float target[3] = {64.0f, -32.0f, -63.0f};
  const float up[3] = {0.0f, -1.0f, 0.0f};
  const auto fr = voxel::culling::extract_frustum(
      eye, target, up, 70.0f * std::numbers::pi_v<float> / 180.0f,
      16.0f / 9.0f, 0.03f, 260.0f);

  // Point-sized AABBs must exactly agree with an independent brute-force
  // check of all six plane half-spaces over a deterministic sample grid.
  int inside_points = 0;
  int outside_points = 0;
  for (int z = -144; z <= 16; z += 4) {
    for (int y = -80; y <= 16; y += 4) {
      for (int x = -16; x <= 144; x += 4) {
        const float p[3] = {static_cast<float>(x), static_cast<float>(y),
                            static_cast<float>(z)};
        bool brute_inside = true;
        for (int plane = 0; plane < 6; ++plane) {
          const float* q = fr.planes[plane];
          if (q[0] * p[0] + q[1] * p[1] + q[2] * p[2] + q[3] < 0.0f) {
            brute_inside = false;
            break;
          }
        }
        CHECK(voxel::culling::aabb_visible(fr, p, p) == brute_inside);
        inside_points += brute_inside ? 1 : 0;
        outside_points += brute_inside ? 0 : 1;
      }
    }
  }
  CHECK(inside_points > 0);
  CHECK(outside_points > 0);

  // The support-vertex AABB test is conservative at frustum corners, so
  // the key chunk invariant is no false negatives against dense samples.
  int sampled_visible_chunks = 0;
  for (int cz = 0; cz < voxel::kSeedChunksZ; ++cz) {
    for (int cx = 0; cx < voxel::kSeedChunksX; ++cx) {
      const float lo[3] = {
          static_cast<float>(cx * voxel::kChunkSizeX),
          -static_cast<float>(voxel::kChunkSizeY),
          -static_cast<float>((cz + 1) * voxel::kChunkSizeZ)};
      const float hi[3] = {
          static_cast<float>((cx + 1) * voxel::kChunkSizeX), 0.0f,
          -static_cast<float>(cz * voxel::kChunkSizeZ)};
      bool sample_inside = false;
      for (int iz = 0; iz <= 8 && !sample_inside; ++iz) {
        for (int iy = 0; iy <= 4 && !sample_inside; ++iy) {
          for (int ix = 0; ix <= 8 && !sample_inside; ++ix) {
            const float p[3] = {
                lo[0] + (hi[0] - lo[0]) * static_cast<float>(ix) / 8.0f,
                lo[1] + (hi[1] - lo[1]) * static_cast<float>(iy) / 4.0f,
                lo[2] + (hi[2] - lo[2]) * static_cast<float>(iz) / 8.0f};
            bool inside = true;
            for (int plane = 0; plane < 6; ++plane) {
              const float* q = fr.planes[plane];
              if (q[0] * p[0] + q[1] * p[1] + q[2] * p[2] + q[3] < 0.0f) {
                inside = false;
                break;
              }
            }
            sample_inside = inside;
          }
        }
      }
      if (sample_inside) {
        ++sampled_visible_chunks;
        CHECK(voxel::culling::aabb_visible(fr, lo, hi));
      }
    }
  }
  CHECK(sampled_visible_chunks > 0);
}

TEST_CASE("culling: degenerate camera bases keep all AABBs instead of producing NaNs") {
  const float eye[3] = {1.0f, 2.0f, 3.0f};
  const float same_target[3] = {1.0f, 2.0f, 3.0f};
  const float target[3] = {1.0f, 2.0f, 4.0f};
  const float parallel_up[3] = {0.0f, 0.0f, 1.0f};
  const float valid_up[3] = {0.0f, 1.0f, 0.0f};
  const float far_min[3] = {10000.0f, 10000.0f, 10000.0f};
  const float far_max[3] = {10001.0f, 10001.0f, 10001.0f};

  const auto zero_forward = voxel::culling::extract_frustum(
      eye, same_target, valid_up, 1.2f, 1.7f, 0.1f, 260.0f);
  const auto parallel_basis = voxel::culling::extract_frustum(
      eye, target, parallel_up, 1.2f, 1.7f, 0.1f, 260.0f);
  CHECK(voxel::culling::aabb_visible(zero_forward, far_min, far_max));
  CHECK(voxel::culling::aabb_visible(parallel_basis, far_min, far_max));
  for (int plane = 0; plane < 6; ++plane) {
    for (int component = 0; component < 4; ++component) {
      CHECK(std::isfinite(zero_forward.planes[plane][component]));
      CHECK(std::isfinite(parallel_basis.planes[plane][component]));
      CHECK(zero_forward.planes[plane][component] == 0.0f);
      CHECK(parallel_basis.planes[plane][component] == 0.0f);
    }
  }
}

TEST_CASE("player: large look deltas wrap yaw and spawn resets the camera") {
  voxel::World world = make_world();
  const auto grid = world.collision_grid();
  voxel::Player player;
  REQUIRE(player.spawn(ws::math::Vec3{64.5f, 40.0f, 64.5f}));

  voxel::Player::MoveInput look{};
  look.look_dx = 10000.0f;  // 25 radians at the default sensitivity
  look.look_dy = 1000.0f;
  player.tick(look, 1.0f / 60.0f, grid);

  const float expected = std::remainder(
      25.0f, 2.0f * std::numbers::pi_v<float>);
  CHECK(player.yaw_radians() == doctest::Approx(expected).epsilon(0.0001));
  CHECK(player.yaw_radians() >= -std::numbers::pi_v<float>);
  CHECK(player.yaw_radians() <= std::numbers::pi_v<float>);

  REQUIRE(player.spawn(ws::math::Vec3{64.5f, 40.0f, 64.5f}));
  const auto look_direction = player.look_direction();
  CHECK(look_direction.x == doctest::Approx(0.0f));
  CHECK(look_direction.y == doctest::Approx(0.0f));
  CHECK(look_direction.z == doctest::Approx(-1.0f));
}

TEST_CASE("player: swept grid controller lands, stays supported, and jumps") {
  voxel::World world = make_world();
  const auto grid = world.collision_grid();
  constexpr int x = 64;
  constexpr int z = 64;
  const int top = world.surface_height(x, z);
  REQUIRE(top >= 0);

  voxel::Player player;
  REQUIRE(player.spawn(ws::math::Vec3{
      static_cast<float>(x) + 0.5f,
      static_cast<float>(top) + 3.0f,
      static_cast<float>(z) + 0.5f}));

  const voxel::Player::MoveInput idle{};
  for (int i = 0; i < 120; ++i) {
    player.tick(idle, 1.0f / 60.0f, grid);
  }
  CHECK(player.grounded());
  CHECK(player.velocity().y == doctest::Approx(0.0f));
  CHECK(player.position().y >= static_cast<float>(top) + 1.0f +
                                  0.9f - 0.01f);
  CHECK_FALSE(grid.overlaps(player.bounds()));

  // Standing still must remain stable without accumulating gravity or
  // sinking incrementally into the supporting voxel.
  const float supported_y = player.position().y;
  for (int i = 0; i < 300; ++i) {
    player.tick(idle, 1.0f / 60.0f, grid);
  }
  CHECK(player.grounded());
  CHECK(player.velocity().y == doctest::Approx(0.0f));
  CHECK(player.position().y == doctest::Approx(supported_y).epsilon(0.0001));

  const float rest_y = player.position().y;
  voxel::Player::MoveInput jump{};
  jump.jump = true;
  player.tick(jump, 1.0f / 60.0f, grid);
  for (int i = 0; i < 18; ++i) {
    player.tick(idle, 1.0f / 60.0f, grid);
  }
  CHECK(player.position().y > rest_y + 1.2f);
  CHECK(player.eye_position().y ==
        doctest::Approx(player.position().y + 0.82f));
}

TEST_CASE("voxel grid: raycast shares the DDA traversal used by interaction") {
  voxel::World world = make_world();
  const auto grid = world.collision_grid();
  const int x = 64;
  const int z = 64;
  const int top = world.surface_height(x, z);
  REQUIRE(top >= 0);
  const auto hit = grid.raycast(
      ws::math::Vec3{static_cast<float>(x) + 0.5f,
                     static_cast<float>(top) + 5.0f,
                     static_cast<float>(z) + 0.5f},
      ws::math::Vec3{0.0f, -1.0f, 0.0f}, 10.0f);
  CHECK(hit.hit);
  CHECK(hit.cell.x == x);
  CHECK(hit.cell.z == z);
  CHECK(hit.normal.y == 1);
  CHECK(hit.distance == doctest::Approx(4.0f));
}

TEST_CASE("voxel grid: swept AABB stops at walls and slides along them") {
  // A one-cell-thick wall at x=3, extending over the player's z/y span.
  struct Grid {
    static bool solid(const void*, int x, int y, int z) noexcept {
      return x == 3 && y >= 0 && y < 4 && z >= -2 && z < 3;
    }
  };
  const ws::physics3d::VoxelGrid3D grid{
      {{-8, -4, -8}, {16, 12, 16}, nullptr, &Grid::solid}};
  const ws::physics3d::Aabb player{
      ws::math::Vec3{1.0f, 1.0f, 0.0f},
      ws::math::Vec3{1.6f, 2.8f, 0.6f}};
  const auto moved = grid.sweep_aabb(player, ws::math::Vec3{4.0f, 0.0f, 2.0f});
  CHECK(moved.hit_x);
  CHECK(moved.bounds.max.x <= doctest::Approx(3.0f).epsilon(0.002));
  CHECK(moved.bounds.min.z > player.min.z + 1.5f);
}

TEST_CASE("voxel grid: high-speed vertical sweep cannot tunnel through floor") {
  struct Grid {
    static bool solid(const void*, int x, int y, int z) noexcept {
      return y == 0 && x >= -2 && x <= 2 && z >= -2 && z <= 2;
    }
  };
  const ws::physics3d::VoxelGrid3D grid{
      {{-4, -2, -4}, {8, 8, 8}, nullptr, &Grid::solid}};
  const ws::physics3d::Aabb player{
      ws::math::Vec3{-0.3f, 5.0f, -0.3f},
      ws::math::Vec3{0.3f, 6.8f, 0.3f}};
  const auto moved = grid.sweep_aabb(player, ws::math::Vec3{0.0f, -20.0f, 0.0f});
  CHECK(moved.hit_y);
  CHECK(moved.bounds.min.y >= doctest::Approx(1.0f).epsilon(0.002));
  CHECK(grid.overlaps(moved.bounds) == false);
}

TEST_CASE("voxel grid: world edits are visible without rebuilding collision data") {
  voxel::World world = make_world();
  const auto grid = world.collision_grid();
  constexpr int x = 64;
  constexpr int z = 64;
  const int y = world.surface_height(x, z);
  REQUIRE(y >= 0);
  CHECK(grid.is_solid(x, y, z));
  REQUIRE(world.set_block(x, y, z, voxel::Block::air));
  CHECK_FALSE(grid.is_solid(x, y, z));
  REQUIRE(world.set_block(x, y, z, voxel::Block::stone));
  CHECK(grid.is_solid(x, y, z));
}

TEST_CASE("menu: the pause layout centers the pair on the frame") {
  const auto title = voxel::menu::layout_title(320.0f, 240.0f, 60.0f);
  CHECK(title.x == doctest::Approx(130.0f));
  CHECK(title.y == doctest::Approx(24.0f));
  // Two buttons, resume above quit, the pair centered both ways: the
  // classic pause-menu read. Any frame size.
  const float fw = 320.0f, fh = 240.0f;
  const auto b = voxel::menu::layout(fw, fh);
  // Horizontal: centered - both buttons share x, the frame's middle.
  CHECK(b[0].x == doctest::Approx((fw - voxel::menu::kButtonW) * 0.5f));
  CHECK(b[1].x == b[0].x);
  CHECK(b[0].w == voxel::menu::kButtonW);
  CHECK(b[0].h == voxel::menu::kButtonH);
  // Vertical: resume on top, quit one gap below, the pair centered.
  CHECK(b[1].y == doctest::Approx(b[0].y + voxel::menu::kButtonH +
                                  voxel::menu::kButtonGap));
  const float pair_h = 2.0f * voxel::menu::kButtonH + voxel::menu::kButtonGap;
  CHECK(b[0].y == doctest::Approx(fh * 0.5f - pair_h * 0.5f));
  // And the pair really is centered: symmetric margins top and bottom.
  CHECK(b[0].y == doctest::Approx(fh - (b[1].y + b[1].h)));
}

TEST_CASE("menu: the click hits the right button, edges exact") {
  const float fw = 320.0f, fh = 240.0f;
  const auto b = voxel::menu::layout(fw, fh);

  // The center of each button is that button's.
  CHECK(voxel::menu::click_action(fw, fh, b[0].x + b[0].w * 0.5f,
                                  b[0].y + b[0].h * 0.5f) == 0);
  CHECK(voxel::menu::click_action(fw, fh, b[1].x + b[1].w * 0.5f,
                                  b[1].y + b[1].h * 0.5f) == 1);

  // The [x, x+w) edges: left/top inclusive, right/bottom exclusive.
  CHECK(voxel::menu::hit(b[0], b[0].x, b[0].y) == true);
  CHECK(voxel::menu::hit(b[0], b[0].x + b[0].w - 0.01f,
                         b[0].y + b[0].h - 0.01f) == true);
  CHECK(voxel::menu::hit(b[0], b[0].x + b[0].w, b[0].y) == false);
  CHECK(voxel::menu::hit(b[0], b[0].x, b[0].y + b[0].h) == false);

  // The two buttons share NO pixel: a click between them (the gap)
  // hits neither - and neither does a click far away.
  const float between_x = b[0].x + b[0].w * 0.5f;
  const float between_y = b[0].y + b[0].h + voxel::menu::kButtonGap * 0.5f;
  CHECK(voxel::menu::click_action(fw, fh, between_x, between_y) == -1);
  CHECK(voxel::menu::click_action(fw, fh, 2.0f, 2.0f) == -1);
}


TEST_CASE("hotbar: nine slots are centered, ordered, and hit-tested") {
  constexpr float fw = 1280.0f;
  constexpr float fh = 720.0f;
  const auto slots = voxel::hotbar::layout(fw, fh);
  const float bar_width = voxel::hotbar::kSlotStep * voxel::hotbar::kSlots;
  CHECK(slots.front().bounds.x ==
        doctest::Approx((fw - bar_width) * 0.5f));
  CHECK(slots.front().bounds.y ==
        doctest::Approx(fh - voxel::hotbar::kBottomMargin -
                        voxel::hotbar::kSlotSize));
  for (int i = 0; i < voxel::hotbar::kSlots; ++i) {
    const auto& slot = slots[static_cast<std::size_t>(i)];
    CHECK(slot.index == i);
    CHECK(slot.bounds.w == voxel::hotbar::kSlotSize);
    CHECK(slot.bounds.h == voxel::hotbar::kSlotSize);
    CHECK(voxel::hotbar::hit(
              slot.bounds, slot.bounds.x, slot.bounds.y));
    CHECK_FALSE(voxel::hotbar::hit(
              slot.bounds, slot.bounds.x + slot.bounds.w,
              slot.bounds.y));
    CHECK(voxel::hotbar::selected(
              fw, fh, slot.bounds.x + slot.bounds.w * 0.5f,
              slot.bounds.y + slot.bounds.h * 0.5f) == i);
  }
  CHECK(voxel::hotbar::selected(fw, fh, 0.0f, 0.0f) == -1);
  CHECK(voxel::hotbar::selected(
            fw, fh, slots[0].bounds.x + slots[0].bounds.w,
            slots[0].bounds.y) == -1);
}

TEST_CASE("settings: sliders are centered, ordered and map clicks to bounded values") {
  constexpr float fw = 1280.0f, fh = 720.0f;
  const auto sliders = voxel::settings_menu::layout(fw, fh);
  for (int i = 0; i < voxel::settings_menu::kSliderCount; ++i) {
    const auto& slider = sliders[static_cast<std::size_t>(i)];
    CHECK(slider.index == i);
    CHECK(slider.bounds.w == voxel::settings_menu::kSliderWidth);
    CHECK(voxel::settings_menu::selected(
              fw, fh, slider.bounds.x + slider.bounds.w * 0.5f,
              slider.bounds.y + slider.bounds.h * 0.5f) == i);
    CHECK(voxel::settings_menu::value_from_x(slider, slider.bounds.x) ==
          doctest::Approx(slider.minimum));
    CHECK(voxel::settings_menu::value_from_x(slider,
              slider.bounds.x + slider.bounds.w) == doctest::Approx(slider.maximum));
    CHECK(voxel::settings_menu::value_from_x(slider,
              slider.bounds.x - 100.0f) == doctest::Approx(slider.minimum));
  }
  CHECK(voxel::settings_menu::selected(fw, fh, 0.0f, 0.0f) == -1);
  const voxel::settings_menu::Settings defaults{};
  CHECK(defaults.mouse_sensitivity == doctest::Approx(0.0025f));
  CHECK(defaults.fov_degrees == doctest::Approx(70.0f));
  CHECK(defaults.render_distance == doctest::Approx(260.0f));
}

TEST_CASE("bench: a default-constructed driver is idle, not running") {
  // The frame loop gates its whole input path on bench_.running() - a
  // Driver that answers TRUE before start() hijacks the app from the
  // first frame: phase 0's constant-yaw "spin" input rotates the camera
  // with no input at all (the field report), the real mouse/keys are
  // bypassed, and request_stop() self-quits at the default seconds.
  // Default construction must mean idle (the app launches plain, no
  // WS_VOXEL_BENCH); only start() wakes the driver.
  voxel::bench::Driver driver{};
  CHECK(!driver.running());
  // And the idle driver hands out no scripted input: a plain frame's
  // MoveInput is the zero struct (nothing pressed, nothing to look).
  const auto in = driver.input(1.0f / 60.0f);
  CHECK(in.look_dx == 0.0f);
  CHECK(in.look_dy == 0.0f);
  CHECK(!in.forward);
  CHECK(!driver.wants_edit());
  // start() is the only wake-up: a two-second run is running, spins
  // (phase 0 answers a constant-yaw look rate), and reports done
  // exactly at its seconds.
  voxel::bench::Config cfg{};
  cfg.seconds = 2.0f;
  cfg.print_header = false;
  driver.start(cfg);
  CHECK(driver.running());
  const auto spin = driver.input(1.0f / 60.0f);
  CHECK(spin.look_dx > 0.0f);
  // The end-of-run read: the app calls frame(dt) (which accumulates
  // elapsed_) before advance_phase(dt) - mimic that order, two
  // one-second frames make a two-second run.
  voxel::perf::FrameTimings t0{};
  voxel::perf::Counters c0{};
  driver.frame(1.0f, t0, c0);
  driver.frame(1.0f, t0, c0);
  CHECK(driver.advance_phase(0.0f));
  CHECK(!driver.running());
}

TEST_CASE("bench: scale mode holds input and measures only after warmup") {
  voxel::bench::Driver driver{};
  voxel::bench::Config cfg{};
  cfg.seconds = 5.0f;
  cfg.warmup_seconds = 2.0f;
  cfg.fixed_scene = true;
  cfg.print_header = false;
  driver.start(cfg);

  const auto input = driver.input(1.0f / 60.0f);
  CHECK(input.look_dx == 0.0f);
  CHECK(input.look_dy == 0.0f);
  CHECK_FALSE(input.forward);
  CHECK_FALSE(input.sprint);
  CHECK_FALSE(driver.wants_edit());

  voxel::perf::FrameTimings timings{};
  timings.total_ms = 0.2f;
  timings.wall_frame_ms = 1.25f;
  const voxel::perf::Counters counters{};
  driver.frame(1.0f, timings, counters);  // warm-up
  CHECK_FALSE(driver.advance_phase(0.0f));
  driver.frame(1.0f, timings, counters);  // measurement starts
  driver.frame(1.0f, timings, counters);
  CHECK_FALSE(driver.advance_phase(0.0f));
  driver.frame(2.0f, timings, counters);
  CHECK(driver.advance_phase(0.0f));
}

TEST_CASE("bench: shadow modes isolate receiver filtering from the depth pass") {
  const voxel::bench::ShadowFlags defaults{};
  CHECK_FALSE(defaults.cast);
  CHECK_FALSE(defaults.receive);
  CHECK(std::string_view(voxel::bench::shadow_mode_name(defaults)) == "off");

  const auto full = voxel::bench::shadow_flags_from_name("full");
  CHECK(full.cast);
  CHECK(full.receive);
  CHECK(std::string_view(voxel::bench::shadow_mode_name(full)) == "full");

  const auto no_receive = voxel::bench::shadow_flags_from_name("no-receive");
  CHECK(no_receive.cast);
  CHECK_FALSE(no_receive.receive);
  CHECK(std::string_view(voxel::bench::shadow_mode_name(no_receive)) ==
        "no-receive");

  const auto off = voxel::bench::shadow_flags_from_name("off");
  CHECK_FALSE(off.cast);
  CHECK_FALSE(off.receive);
  CHECK(std::string_view(voxel::bench::shadow_mode_name(off)) == "off");

  // Invalid input is deliberately safe: preserve the game's default,
  // which has directional shadow mapping disabled.
  const auto invalid = voxel::bench::shadow_flags_from_name("invalid");
  CHECK_FALSE(invalid.cast);
  CHECK_FALSE(invalid.receive);
}

TEST_CASE("atlas: the face->tile map matches the block vocabulary") {
  // The generated header's map, pinned: grass wears the grass TOP on
  // top, DIRT on bottom, the grass SIDE everywhere else; the log wears
  // its top on the ends, the side texture on the sides; dirt/stone/sand
  // are uniform. Face order is world.cpp's kFaces:
  //   0 top  1 bottom  2 east  3 west  4 south  5 north.
  using B = voxel::Block;
  const auto t = [](B block, int face) {
    return voxel::atlas::kTileFor[static_cast<std::size_t>(block)][face];
  };
  CHECK(t(B::grass, 0) == 0);   // grass_top
  CHECK(t(B::grass, 1) == 1);   // dirt
  CHECK(t(B::grass, 2) == 2);   // grass_side
  CHECK(t(B::grass, 5) == 2);
  CHECK(t(B::dirt, 0) == 1);    // dirt everywhere
  CHECK(t(B::dirt, 4) == 1);
  CHECK(t(B::stone, 3) == 3);   // stone everywhere
  CHECK(t(B::wood, 0) == 4);    // log_top
  CHECK(t(B::wood, 1) == 4);
  CHECK(t(B::wood, 2) == 5);    // log_side
  CHECK(t(B::wood, 5) == 5);
  CHECK(t(B::sand, 0) == 6);    // sand everywhere
  CHECK(t(B::sand, 5) == 6);
}

TEST_CASE("atlas: the automatic creator's derived contract is pinned") {
  // scripts/create_atlas.py derives the tile set from the asset
  // directory + manifest (apps/voxel_game/assets - the repo's own
  // original art); these pins hold the derivation still matches what
  // the game reads. The first eight slots cover the base blocks; the
  // shipped 25-tile set adds one slot per further block after water.
  CHECK(voxel::atlas::kTileCount >= 8);
  CHECK(voxel::atlas::kTilePixels == 64);
  // First-use order: grass top, dirt, grass side, stone, log top,
  // log side, sand, water - the manifest the creator pinned.
  CHECK(std::string(voxel::atlas::kTileNames[0]) == "grass_top");
  CHECK(std::string(voxel::atlas::kTileNames[1]) == "dirt");
  CHECK(std::string(voxel::atlas::kTileNames[2]) == "grass_side");
  CHECK(std::string(voxel::atlas::kTileNames[3]) == "stone");
  CHECK(std::string(voxel::atlas::kTileNames[4]) == "log_top");
  CHECK(std::string(voxel::atlas::kTileNames[5]) == "log_side");
  CHECK(std::string(voxel::atlas::kTileNames[6]) == "sand");
  CHECK(std::string(voxel::atlas::kTileNames[7]) == "water");
  if (voxel::atlas::kTileCount >= 15) {
    CHECK(std::string(voxel::atlas::kTileNames[8]) == "cobblestone");
    CHECK(std::string(voxel::atlas::kTileNames[9]) == "planks");
    CHECK(std::string(voxel::atlas::kTileNames[10]) == "bricks");
    CHECK(std::string(voxel::atlas::kTileNames[11]) == "glass");
    CHECK(std::string(voxel::atlas::kTileNames[12]) == "leaves");
    CHECK(std::string(voxel::atlas::kTileNames[13]) == "coal_ore");
    CHECK(std::string(voxel::atlas::kTileNames[14]) == "iron_ore");
    CHECK(voxel::atlas::kTileFor[7][0] == 8);   // cobblestone
    CHECK(voxel::atlas::kTileFor[8][0] == 9);   // planks
    CHECK(voxel::atlas::kTileFor[9][0] == 10);  // bricks
    CHECK(voxel::atlas::kTileFor[10][0] == 11); // glass
    CHECK(voxel::atlas::kTileFor[11][0] == 12); // leaves
    CHECK(voxel::atlas::kTileFor[12][0] == 13); // coal ore
    CHECK(voxel::atlas::kTileFor[13][0] == 14); // iron ore
  }
  // The shipped 25-tile set pins the late-block slots too: one tile
  // per block after iron ore, in Block enum order.
  if (voxel::atlas::kTileCount >= 25) {
    CHECK(std::string(voxel::atlas::kTileNames[15]) == "gravel");
    CHECK(std::string(voxel::atlas::kTileNames[16]) == "clay");
    CHECK(std::string(voxel::atlas::kTileNames[17]) == "snow");
    CHECK(std::string(voxel::atlas::kTileNames[18]) == "ice");
    CHECK(std::string(voxel::atlas::kTileNames[19]) == "sandstone");
    CHECK(std::string(voxel::atlas::kTileNames[20]) == "mud");
    CHECK(std::string(voxel::atlas::kTileNames[21]) == "mossy_cobblestone");
    CHECK(std::string(voxel::atlas::kTileNames[22]) == "red_sand");
    CHECK(std::string(voxel::atlas::kTileNames[23]) == "basalt");
    CHECK(std::string(voxel::atlas::kTileNames[24]) == "peat");
    CHECK(voxel::atlas::kTileFor[14][0] == 15); // gravel
    CHECK(voxel::atlas::kTileFor[20][0] == 21); // mossy stone
  }
  // The (block, face) table: grass top 0, grass bottom dirt, sides
  // grass_side; wood top/bottom log_top, sides log_side; water on top
  // only; air -1 (never meshed). The shipped asset table extends the
  // same first-use order through every further block.
  CHECK(voxel::atlas::kTileFor[1][0] == 0);
  CHECK(voxel::atlas::kTileFor[1][1] == 1);
  CHECK(voxel::atlas::kTileFor[1][2] == 2);
  CHECK(voxel::atlas::kTileFor[1][5] == 2);
  CHECK(voxel::atlas::kTileFor[2][0] == 1);   // dirt everywhere
  CHECK(voxel::atlas::kTileFor[4][0] == 4);   // wood top = log_top
  CHECK(voxel::atlas::kTileFor[4][2] == 5);   // wood sides = log_side
  CHECK(voxel::atlas::kTileFor[5][0] == 6);   // sand
  CHECK(voxel::atlas::kTileFor[6][0] == 7);   // water top only
  CHECK(voxel::atlas::kTileFor[6][1] == -1);  // water sides never read
  CHECK(voxel::atlas::kTileFor[0][0] == -1);  // air
  // Every slot the table names exists (the PNG walk answers every
  // named slot and refuses the rest).
  for (int b = 1; b < static_cast<int>(voxel::Block::count_); ++b) {
    for (int f = 0; f < 6; ++f) {
      const int tile = voxel::atlas::kTileFor[b][f];
      if (tile < 0) {
        continue;
      }
      std::size_t bytes = 0;
      CHECK(voxel::atlas::tile_png(tile, bytes) != nullptr);
      CHECK(bytes > 0);
    }
  }
  std::size_t dead = 0;
  CHECK(voxel::atlas::tile_png(voxel::atlas::kTileCount, dead) == nullptr);
  CHECK(dead == 0);
}

TEST_CASE("inventory: stack merging, overflow and removal") {
  voxel::Inventory inventory;
  CHECK(inventory.add(voxel::Item::stone, 60) == 60);
  CHECK(inventory.add(voxel::Item::stone, 10) == 10);
  CHECK(inventory.count(voxel::Item::stone) == 70);
  CHECK(inventory.slot(0).count == 64);
  CHECK(inventory.slot(1).count == 6);
  CHECK_FALSE(inventory.remove(voxel::Item::stone, 71));
  CHECK(inventory.remove(voxel::Item::stone, 65));
  CHECK(inventory.count(voxel::Item::stone) == 5);
}

TEST_CASE("inventory: swapping moves a stack into the selected hotbar slot") {
  voxel::Inventory inventory;
  CHECK(inventory.add(voxel::Item::grass, 12) == 12);
  CHECK(inventory.add(voxel::Item::iron_ore, 5) == 5);
  inventory.swap_slots(0, 1);
  CHECK(inventory.slot(0).item == voxel::Item::iron_ore);
  CHECK(inventory.slot(0).count == 5);
  CHECK(inventory.slot(1).item == voxel::Item::grass);
  CHECK(inventory.slot(1).count == 12);
  inventory.swap_slots(0, 99);
  CHECK(inventory.slot(0).item == voxel::Item::iron_ore);
}

TEST_CASE("crafting: consumes ingredients and creates output atomically") {
  voxel::Inventory inventory;
  CHECK(inventory.add(voxel::Item::wood, 2) == 2);
  const auto& planks = voxel::kRecipes[0];
  REQUIRE(voxel::can_craft(inventory, planks));
  CHECK(voxel::craft(inventory, planks));
  CHECK(inventory.count(voxel::Item::wood) == 1);
  CHECK(inventory.count(voxel::Item::planks) == 4);
  CHECK(voxel::craft(inventory, planks));
  CHECK(inventory.count(voxel::Item::wood) == 0);
  CHECK(inventory.count(voxel::Item::planks) == 8);
  CHECK_FALSE(voxel::craft(inventory, planks));
}

TEST_CASE("worldgen: climate fields create distinct plains, desert and mountain surfaces") {
  const voxel::World world = make_world();
  int grass = 0;
  int sand = 0;
  int exposed_stone = 0;
  for (int x = 0; x < voxel::kSeedSizeX; ++x) {
    for (int z = 0; z < voxel::kSeedSizeZ; ++z) {
      const int y = world.surface_height(x, z);
      if (y < 0) continue;
      const auto top = world.block_at(x, y, z);
      grass += top == voxel::Block::grass;
      sand += top == voxel::Block::sand;
      exposed_stone += top == voxel::Block::stone;
    }
  }
  CHECK(grass > 100);
  CHECK(sand > 20);
  CHECK(exposed_stone > 0);
}

TEST_CASE("worldgen: lakes and river channels reach the water plane") {
  const voxel::World world = make_world();
  int water_cells = 0;
  int exposed_water_tops = 0;
  for (int x = 0; x < voxel::kSeedSizeX; ++x) {
    for (int z = 0; z < voxel::kSeedSizeZ; ++z) {
      for (int y = 0; y < voxel::kChunkSizeY - 1; ++y) {
        if (world.block_at(x, y, z) != voxel::Block::water) continue;
        ++water_cells;
        if (world.block_at(x, y + 1, z) == voxel::Block::air) {
          ++exposed_water_tops;
        }
      }
    }
  }
  CHECK(water_cells > 0);
  CHECK(exposed_water_tops > 0);
}

TEST_CASE("worldgen: 3D caves carve connected underground air pockets") {
  const voxel::World world = make_world();
  int underground_air = 0;
  for (int x = 1; x < voxel::kSeedSizeX - 1; ++x) {
    for (int z = 1; z < voxel::kSeedSizeZ - 1; ++z) {
      const int surface = world.surface_height(x, z);
      for (int y = 4; y < surface - 4; ++y) {
        underground_air += world.block_at(x, y, z) == voxel::Block::air;
      }
    }
  }
  CHECK(underground_air > 0);
}

TEST_CASE("worldgen: ore veins form neighboring deposits") {
  const voxel::World world = make_world();
  int adjacent_ore_pairs = 0;
  for (int x = 1; x < voxel::kSeedSizeX - 1; ++x) {
    for (int z = 1; z < voxel::kSeedSizeZ - 1; ++z) {
      for (int y = 4; y < 23; ++y) {
        const auto block = world.block_at(x, y, z);
        if (block != voxel::Block::coal_ore &&
            block != voxel::Block::iron_ore) continue;
        adjacent_ore_pairs +=
            world.block_at(x + 1, y, z) == block ||
            world.block_at(x, y + 1, z) == block ||
            world.block_at(x, y, z + 1) == block;
      }
    }
  }
  CHECK(adjacent_ore_pairs > 0);
}

TEST_CASE("worldgen: ores and leaves use the expanded block palette") {
  const voxel::World world = make_world();
  int coal = 0, iron = 0, leaves = 0;
  for (int x = 0; x < voxel::kSeedSizeX; ++x)
    for (int z = 0; z < voxel::kSeedSizeZ; ++z)
      for (int y = 0; y < voxel::kChunkSizeY; ++y) {
        const auto b = world.block_at(x,y,z);
        coal += b == voxel::Block::coal_ore;
        iron += b == voxel::Block::iron_ore;
        leaves += b == voxel::Block::leaves;
      }
  CHECK(coal > 0);
  CHECK(iron > 0);
  CHECK(leaves > 0);
}
TEST_CASE("culling: independent frustum oracle covers multiple camera poses") {
  struct CameraCase {
    std::array<float, 3> eye;
    std::array<float, 3> direction;
    float fov_degrees;
    float aspect;
  };
  const CameraCase cameras[] = {
      {{64.0f, -32.0f, -64.0f}, {0.19f, 0.07f, -0.98f}, 63.0f,
       16.0f / 9.0f},
      {{64.0f, -32.0f, -64.0f}, {0.99f, 0.04f, -0.10f}, 87.0f,
       4.0f / 3.0f},
      {{36.0f, -18.0f, -82.0f}, {-0.24f, -0.26f, 0.94f}, 101.0f,
       16.0f / 10.0f},
  };

  constexpr float kNear = 0.03f;
  constexpr float kFar = 260.0f;
  // The oracle evaluates in delta space (point - eye, magnitudes ~tens),
  // while aabb_visible evaluates plane offsets against absolute world
  // coordinates (magnitudes ~hundreds), so the two disagree by float
  // rounding on the order of 1e-5 near a plane boundary. The inside/
  // outside reference bands must be wider than that disagreement, or a
  // grid point that lands within it flips between platforms (a point
  // 1.7e-5 outside plane 2 broke the GCC 14 Linux baseline).
  constexpr float kMargin = 1.0e-3f;
  const float up_hint[3] = {0.0f, -1.0f, 0.0f};

  for (const CameraCase& camera : cameras) {
    float forward[3] = {camera.direction[0], camera.direction[1],
                        camera.direction[2]};
    const float forward_length = std::sqrt(
        forward[0] * forward[0] + forward[1] * forward[1] +
        forward[2] * forward[2]);
    REQUIRE(forward_length > 0.0f);
    for (float& component : forward) component /= forward_length;

    // Build the reference camera basis independently from the extracted
    // plane coefficients. This oracle uses camera-space inequalities:
    // near <= depth <= far, |horizontal| <= depth*tan(half-FOVx),
    // |vertical| <= depth*tan(half-FOVy).
    float right[3] = {
        forward[1] * up_hint[2] - forward[2] * up_hint[1],
        forward[2] * up_hint[0] - forward[0] * up_hint[2],
        forward[0] * up_hint[1] - forward[1] * up_hint[0]};
    const float right_length = std::sqrt(
        right[0] * right[0] + right[1] * right[1] + right[2] * right[2]);
    REQUIRE(right_length > 0.0f);
    for (float& component : right) component /= right_length;
    const float up[3] = {
        right[1] * forward[2] - right[2] * forward[1],
        right[2] * forward[0] - right[0] * forward[2],
        right[0] * forward[1] - right[1] * forward[0]};

    const float fov = camera.fov_degrees *
                      std::numbers::pi_v<float> / 180.0f;
    const float tan_vertical = std::tan(fov * 0.5f);
    const float tan_horizontal = tan_vertical * camera.aspect;
    const float target[3] = {
        camera.eye[0] + forward[0],
        camera.eye[1] + forward[1],
        camera.eye[2] + forward[2]};
    const auto fr = voxel::culling::extract_frustum(
        camera.eye.data(), target, up_hint, fov, camera.aspect,
        kNear, kFar);
    const auto dot3 = [](const float a[3], const float b[3]) {
      return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
    };

    int inside_points = 0;
    int outside_points = 0;
    int sampled_chunks = 0;
    int accepted_chunks = 0;
    int rejected_chunks = 0;

    for (int cz = 0; cz < voxel::kSeedChunksZ; ++cz) {
      for (int cx = 0; cx < voxel::kSeedChunksX; ++cx) {
        const float lo[3] = {
            static_cast<float>(cx * voxel::kChunkSizeX),
            -static_cast<float>(voxel::kChunkSizeY),
            -static_cast<float>((cz + 1) * voxel::kChunkSizeZ)};
        const float hi[3] = {
            static_cast<float>((cx + 1) * voxel::kChunkSizeX), 0.0f,
            -static_cast<float>(cz * voxel::kChunkSizeZ)};

        bool has_interior_sample = false;
        for (int iz = 0; iz <= 8; ++iz) {
          for (int iy = 0; iy <= 4; ++iy) {
            for (int ix = 0; ix <= 8; ++ix) {
              const float point[3] = {
                  lo[0] + (hi[0] - lo[0]) * static_cast<float>(ix) / 8.0f,
                  lo[1] + (hi[1] - lo[1]) * static_cast<float>(iy) / 4.0f,
                  lo[2] + (hi[2] - lo[2]) * static_cast<float>(iz) / 8.0f};
              const float delta[3] = {
                  point[0] - camera.eye[0],
                  point[1] - camera.eye[1],
                  point[2] - camera.eye[2]};
              const float depth = dot3(delta, forward);
              const float horizontal = dot3(delta, right);
              const float vertical = dot3(delta, up);
              const float horizontal_limit = depth * tan_horizontal;
              const float vertical_limit = depth * tan_vertical;

              const bool reference_inside =
                  depth > kNear + kMargin && depth < kFar - kMargin &&
                  std::abs(horizontal) < horizontal_limit - kMargin &&
                  std::abs(vertical) < vertical_limit - kMargin;
              const bool reference_outside =
                  depth < kNear - kMargin || depth > kFar + kMargin ||
                  std::abs(horizontal) > horizontal_limit + kMargin ||
                  std::abs(vertical) > vertical_limit + kMargin;

              if (reference_inside) {
                ++inside_points;
                has_interior_sample = true;
                CHECK(voxel::culling::aabb_visible(fr, point, point));
              } else if (reference_outside) {
                ++outside_points;
                CHECK_FALSE(voxel::culling::aabb_visible(fr, point, point));
              }
            }
          }
        }

        const bool accepted = voxel::culling::aabb_visible(fr, lo, hi);
        if (accepted) {
          ++accepted_chunks;
        } else {
          ++rejected_chunks;
        }
        if (has_interior_sample) {
          ++sampled_chunks;
          // A visible point inside the chunk is a strict no-false-negative
          // requirement. Corner-only overlap may conservatively add chunks.
          CHECK(accepted);
        }
      }
    }

    CHECK(inside_points > 0);
    CHECK(outside_points > 0);
    CHECK(sampled_chunks > 0);
    CHECK(accepted_chunks > 0);
    CHECK(rejected_chunks > 0);
  }
}

TEST_CASE("player: replaying the same input sequence is bit-for-bit deterministic") {
  voxel::World world_a;
  voxel::World world_b;
  world_a.generate(0x51A7E5u);
  world_b.generate(0x51A7E5u);
  const auto grid_a = world_a.collision_grid();
  const auto grid_b = world_b.collision_grid();
  const int surface = world_a.surface_height(64, 64);
  REQUIRE(surface >= 0);

  voxel::Player first;
  voxel::Player replay;
  const ws::math::Vec3 spawn{
      64.5f, static_cast<float>(surface) + 4.0f, 64.5f};
  REQUIRE(first.spawn(spawn));
  REQUIRE(replay.spawn(spawn));

  const auto same_bits = [](float lhs, float rhs) {
    return std::bit_cast<std::uint32_t>(lhs) ==
           std::bit_cast<std::uint32_t>(rhs);
  };
  const auto compare_state = [&]() {
    const auto a_position = first.position();
    const auto b_position = replay.position();
    CHECK(same_bits(a_position.x, b_position.x));
    CHECK(same_bits(a_position.y, b_position.y));
    CHECK(same_bits(a_position.z, b_position.z));

    const auto a_velocity = first.velocity();
    const auto b_velocity = replay.velocity();
    CHECK(same_bits(a_velocity.x, b_velocity.x));
    CHECK(same_bits(a_velocity.y, b_velocity.y));
    CHECK(same_bits(a_velocity.z, b_velocity.z));
    CHECK(same_bits(first.yaw_radians(), replay.yaw_radians()));

    const auto a_look = first.look_direction();
    const auto b_look = replay.look_direction();
    CHECK(same_bits(a_look.x, b_look.x));
    CHECK(same_bits(a_look.y, b_look.y));
    CHECK(same_bits(a_look.z, b_look.z));
    CHECK(first.grounded() == replay.grounded());
  };

  constexpr int kFrames = 720;
  for (int frame = 0; frame < kFrames; ++frame) {
    voxel::Player::MoveInput input{};
    input.forward = frame < 160 || (frame >= 420 && frame < 550);
    input.left = frame >= 160 && frame < 260;
    input.right = frame >= 260 && frame < 420;
    input.back = frame >= 620 && frame < 700;
    input.sprint = frame % 240 >= 180;
    input.jump = frame == 0 || frame == 160 || frame == 420 || frame == 620;
    input.look_dx =
        static_cast<float>((frame * 17) % 19 - 9) * 0.125f;
    input.look_dy =
        static_cast<float>((frame * 11) % 15 - 7) * 0.0625f;
    const float dt = frame % 3 == 0 ? 1.0f / 60.0f
                     : frame % 3 == 1 ? 1.0f / 120.0f
                                      : 1.0f / 75.0f;

    first.tick(input, dt, grid_a);
    replay.tick(input, dt, grid_b);
    compare_state();
  }
}

TEST_CASE("menu: touching rectangles have unambiguous half-open edge ownership") {
  using voxel::menu::Button;

  const Button left{0.0f, 0.0f, 10.0f, 10.0f};
  const Button right{10.0f, 0.0f, 10.0f, 10.0f};
  CHECK_FALSE(voxel::menu::hit(left, 10.0f, 5.0f));
  CHECK(voxel::menu::hit(right, 10.0f, 5.0f));

  const Button top{0.0f, 0.0f, 10.0f, 10.0f};
  const Button bottom{0.0f, 10.0f, 10.0f, 10.0f};
  CHECK_FALSE(voxel::menu::hit(top, 5.0f, 10.0f));
  CHECK(voxel::menu::hit(bottom, 5.0f, 10.0f));

  // Four rectangles meet at (10,10). The half-open convention assigns
  // the shared corner to exactly the bottom-right rectangle.
  const Button top_left{0.0f, 0.0f, 10.0f, 10.0f};
  const Button top_right{10.0f, 0.0f, 10.0f, 10.0f};
  const Button bottom_left{0.0f, 10.0f, 10.0f, 10.0f};
  const Button bottom_right{10.0f, 10.0f, 10.0f, 10.0f};
  CHECK_FALSE(voxel::menu::hit(top_left, 10.0f, 10.0f));
  CHECK_FALSE(voxel::menu::hit(top_right, 10.0f, 10.0f));
  CHECK_FALSE(voxel::menu::hit(bottom_left, 10.0f, 10.0f));
  CHECK(voxel::menu::hit(bottom_right, 10.0f, 10.0f));

  constexpr float fw = 320.0f;
  constexpr float fh = 240.0f;
  CHECK(voxel::menu::click_action(fw, fh, -0.01f, fh * 0.5f) == -1);
  CHECK(voxel::menu::click_action(fw, fh, fw + 0.01f, fh * 0.5f) == -1);
  CHECK(voxel::menu::click_action(fw, fh, fw * 0.5f, -0.01f) == -1);
  CHECK(voxel::menu::click_action(fw, fh, fw * 0.5f, fh + 0.01f) == -1);
}

TEST_CASE("perf: frame evidence structs start clear and duration conversion is exact") {
  const auto t0 = std::chrono::steady_clock::time_point{};
  const auto t1 = t0 + std::chrono::microseconds{125000};
  CHECK(voxel::perf::ms_since(t0, t1) == doctest::Approx(125.0f));

  const voxel::perf::FrameTimings timings{};
  CHECK(timings.total_ms == 0.0f);
  CHECK(timings.wall_frame_ms == 0.0f);
  CHECK(timings.physics_ms == 0.0f);
  CHECK(timings.cpu_mesh_ms == 0.0f);
  CHECK(timings.upload_ms == 0.0f);
  CHECK(timings.draw_ms == 0.0f);
  CHECK(timings.gpu_frame_ms == 0.0f);
  CHECK_FALSE(timings.gpu_frame_valid);
  CHECK(timings.upload_bytes == 0);
  CHECK(timings.mesh_vertices == 0);
  CHECK(timings.mesh_indices == 0);
  CHECK(timings.mesh_jobs == 0);
  CHECK(timings.upload_capacity_growths == 0);

  const voxel::perf::Counters counters{};
  CHECK(counters.draw_calls == 0);
  CHECK(counters.triangles == 0);
  CHECK(counters.bodies == 0);
  CHECK(counters.meshes == 0);
  CHECK(counters.chunk_vis == 0);
}


TEST_CASE("packed meshing: section origins, faces, UVs and winding are exact") {
  using ws::ui::r3d::VoxelFace;
  voxel::CpuMeshData source;
  source.vertices.resize(6);
  const float origin[3] = {-32.0f, -64.0f, -48.0f};
  const float normals[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0},
                               {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
  for (std::size_t i = 0; i < source.vertices.size(); ++i) {
    source.vertices[i].pos[0] = origin[0] + static_cast<float>(i);
    source.vertices[i].pos[1] = origin[1] - 64.0f;
    source.vertices[i].pos[2] = origin[2] - 16.0f;
    source.vertices[i].uv[0] = static_cast<float>(i);
    source.vertices[i].uv[1] = 255.0f;
    source.vertices[i].tile = static_cast<std::uint8_t>(i);
    source.vertices[i].ao = static_cast<std::uint8_t>(i % 4);
    source.vertices[i].light = static_cast<std::uint8_t>(17 + i);
    for (int axis = 0; axis < 3; ++axis)
      source.vertices[i].normal[axis] = normals[i][axis];
  }
  source.indices = {0, 1, 2, 2, 3, 0, 4, 5, 0};
  const auto packed = voxel::pack_voxel_mesh(source, {-2, 1, 3});
  REQUIRE(packed.has_value());
  REQUIRE(packed->vertices.size() == source.vertices.size());
  CHECK(packed->indices == source.indices);
  for (std::size_t i = 0; i < packed->vertices.size(); ++i) {
    CHECK(packed->vertices[i].pos[0] == i);
    CHECK(packed->vertices[i].pos[1] == 0);
    CHECK(packed->vertices[i].pos[2] == 0);
    CHECK(packed->vertices[i].uv[0] == i);
    CHECK(packed->vertices[i].uv[1] == 255);
    CHECK(packed->vertices[i].tile == i);
    CHECK(packed->vertices[i].face == static_cast<VoxelFace>(i));
    CHECK(packed->vertices[i].ao == i % 4);
    CHECK(packed->vertices[i].light == 17 + i);
  }
}

TEST_CASE("packed meshing: real mesher pins every face, tile and supplied vertex") {
  using ws::ui::r3d::VoxelFace;
  struct BlockCase {
    voxel::Block block;
    int tiles[6];
  };
  constexpr BlockCase cases[] = {
      {voxel::Block::grass, {0, 1, 2, 2, 2, 2}},
      {voxel::Block::wood, {4, 4, 5, 5, 5, 5}},
  };
  // kFaces is top/bottom/east/west/south/north. These are hand-derived
  // RENDER-space corners for the single cell at game (71,72,73), in the
  // mesher's documented 0,1,2 / 2,3,0 quad order.
  constexpr float expected_positions[6][4][3] = {
      {{71, -73, -74}, {72, -73, -74}, {72, -73, -73}, {71, -73, -73}},
      {{71, -72, -73}, {72, -72, -73}, {72, -72, -74}, {71, -72, -74}},
      {{72, -72, -74}, {72, -72, -73}, {72, -73, -73}, {72, -73, -74}},
      {{71, -72, -73}, {71, -72, -74}, {71, -73, -74}, {71, -73, -73}},
      {{71, -72, -74}, {72, -72, -74}, {72, -73, -74}, {71, -73, -74}},
      {{72, -72, -73}, {71, -72, -73}, {71, -73, -73}, {72, -73, -73}},
  };
  constexpr float expected_normals[6][3] = {
      {0, -1, 0}, {0, 1, 0}, {1, 0, 0},
      {-1, 0, 0}, {0, 0, -1}, {0, 0, 1},
  };
  constexpr VoxelFace expected_faces[] = {
      VoxelFace::negative_y, VoxelFace::positive_y,
      VoxelFace::positive_x, VoxelFace::negative_x,
      VoxelFace::negative_z, VoxelFace::positive_z,
  };
  constexpr int expected_uv[4][2] = {{0, 1}, {1, 1}, {1, 0}, {0, 0}};

  for (const BlockCase& block_case : cases) {
    voxel::ChunkMeshSnapshot snapshot{};
    snapshot.cx = 4;
    snapshot.cy = 1;
    snapshot.cz = 4;
    snapshot.blocks[voxel::ChunkMeshSnapshot::index(7, 8, 9)] =
        block_case.block;
    std::vector<voxel::CpuMeshData> meshes;
    voxel::mesh_chunk_snapshot(snapshot, meshes);
    REQUIRE(meshes.size() == voxel::kRenderClassCount);
    for (std::size_t i = 0; i < meshes.size(); ++i) {
      CHECK(meshes[i].render_class == static_cast<voxel::RenderClass>(i));
    }
    CHECK_FALSE(meshes[voxel::render_class_index(
        voxel::RenderClass::opaque)].vertices.empty());
    CHECK(meshes[voxel::render_class_index(
        voxel::RenderClass::cutout)].vertices.empty());
    CHECK(meshes[voxel::render_class_index(
        voxel::RenderClass::liquid)].vertices.empty());

    std::vector<ws::ui::r3d::VoxelMeshData> packed(meshes.size());
    for (std::size_t mesh_index = 0; mesh_index < meshes.size(); ++mesh_index) {
      if (meshes[mesh_index].vertices.empty()) continue;
      auto converted = voxel::pack_voxel_mesh(meshes[mesh_index], {4, 1, 4});
      REQUIRE(converted.has_value());
      packed[mesh_index] = std::move(*converted);
    }

    std::size_t visible_faces = 0;
    for (int fi = 0; fi < 6; ++fi) {
      CAPTURE(static_cast<int>(block_case.block));
      CAPTURE(fi);
      const int expected_tile = block_case.tiles[fi];
      const voxel::CpuMeshData* quad_mesh = nullptr;
      std::size_t quad = 0;
      for (std::size_t mesh_index = 0; mesh_index < meshes.size(); ++mesh_index) {
        const auto& mesh = meshes[mesh_index];
        REQUIRE(mesh.vertices.size() % 4 == 0);
        for (std::size_t q = 0; q < mesh.vertices.size() / 4; ++q) {
          const auto& vertex = mesh.vertices[q * 4];
          bool normal_matches = true;
          for (int axis = 0; axis < 3; ++axis) {
            normal_matches &=
                vertex.normal[axis] == expected_normals[fi][axis];
          }
          if (!normal_matches) continue;
          ++visible_faces;
          quad_mesh = &mesh;
          quad = q;
          CHECK(static_cast<int>(vertex.tile) == expected_tile);
        }
      }
      REQUIRE(quad_mesh != nullptr);
      REQUIRE(quad_mesh->indices.size() == quad_mesh->vertices.size() / 4 * 6);
      const std::uint32_t base = static_cast<std::uint32_t>(quad * 4);
      const std::size_t index = quad * 6;
      const std::uint32_t expected_indices[] = {
          base, base + 1, base + 2, base + 2, base + 3, base};
      for (std::size_t i = 0; i < 6; ++i) {
        CHECK(quad_mesh->indices[index + i] == expected_indices[i]);
      }

      const auto& packed_mesh =
          packed[voxel::render_class_index(quad_mesh->render_class)];
      REQUIRE(packed_mesh.vertices.size() == quad_mesh->vertices.size());
      CHECK(packed_mesh.indices == quad_mesh->indices);
      for (std::size_t corner = 0; corner < 4; ++corner) {
        const auto& source = quad_mesh->vertices[quad * 4 + corner];
        const auto& output = packed_mesh.vertices[quad * 4 + corner];
        for (int axis = 0; axis < 3; ++axis) {
          CHECK(source.pos[axis] == expected_positions[fi][corner][axis]);
          CHECK(source.normal[axis] == expected_normals[fi][axis]);
        }
        CHECK(source.uv[0] == expected_uv[corner][0]);
        CHECK(source.uv[1] == expected_uv[corner][1]);
        CHECK(source.ao == 3);
        CHECK(source.light == 0);
        CHECK(output.uv[0] == expected_uv[corner][0]);
        CHECK(output.uv[1] == expected_uv[corner][1]);
        CHECK(output.tile == expected_tile);
        CHECK(output.face == expected_faces[fi]);
        CHECK(output.ao == 3);
        CHECK(output.light == 0);

        // Reproduce the shader's local-position read and the game's draw
        // translation. The result must be the original render-space vertex.
        const auto origin = voxel::section_render_min({4, 1, 4});
        const float restored[] = {
            origin[0] + static_cast<float>(output.pos[0]),
            origin[1] + static_cast<float>(output.pos[1]),
            origin[2] + static_cast<float>(output.pos[2]),
        };
        for (int axis = 0; axis < 3; ++axis) {
          CHECK(restored[axis] == source.pos[axis]);
        }
      }

      const auto& p = quad_mesh->vertices;
      const std::size_t v = quad * 4;
      float edge1[3], edge2[3], cross[3];
      for (int axis = 0; axis < 3; ++axis) {
        edge1[axis] = p[v + 1].pos[axis] - p[v].pos[axis];
        edge2[axis] = p[v + 2].pos[axis] - p[v].pos[axis];
      }
      cross[0] = edge1[1] * edge2[2] - edge1[2] * edge2[1];
      cross[1] = edge1[2] * edge2[0] - edge1[0] * edge2[2];
      cross[2] = edge1[0] * edge2[1] - edge1[1] * edge2[0];
      const float facing = cross[0] * expected_normals[fi][0] +
                           cross[1] * expected_normals[fi][1] +
                           cross[2] * expected_normals[fi][2];
      CHECK(facing > 0.0f);
    }
    CHECK(visible_faces == 6);
  }
}

TEST_CASE("meshing: every solid neighbor suppresses exactly the shared faces") {
  constexpr int kCells = voxel::kBlocksPerChunk;
  for (int fi = 0; fi < 6; ++fi) {
    CAPTURE(fi);
    voxel::ChunkMeshSnapshot snapshot{};
    snapshot.blocks[voxel::ChunkMeshSnapshot::index(7, 8, 9)] =
        voxel::Block::grass;
    const auto& face = voxel::meshing::kFaces[fi];
    snapshot.blocks[voxel::ChunkMeshSnapshot::index(
        7 + face.dx, 8 + face.dy, 9 + face.dz)] = voxel::Block::stone;
    const auto classified = voxel::meshing::classify_chunk_faces(snapshot);
    const std::size_t center = static_cast<std::size_t>(
        voxel::block_index(7, 8, 9));
    const std::size_t neighbor = static_cast<std::size_t>(voxel::block_index(
        7 + face.dx, 8 + face.dy, 9 + face.dz));
    CHECK(classified[static_cast<std::size_t>(fi) * kCells + center] == -1);
    CHECK(classified[static_cast<std::size_t>(fi ^ 1) * kCells + neighbor] == -1);
    for (int other = 0; other < 6; ++other) {
      if (other == fi) continue;
      const int expected = voxel::atlas::kTileFor
          [static_cast<std::size_t>(voxel::Block::grass)][other];
      CHECK(classified[static_cast<std::size_t>(other) * kCells + center] ==
            expected);
    }
  }
}

TEST_CASE("packed meshing: lossy or invalid conversion fails before upload") {
  voxel::CpuMeshData source;
  source.vertices.resize(1);
  source.vertices[0].normal[1] = 1.0f;
  source.indices = {0, 0, 0};
  CHECK(voxel::pack_voxel_mesh(source, {}).has_value());

  source.vertices[0].pos[0] = 0.5f;
  CHECK_FALSE(voxel::pack_voxel_mesh(source, {}).has_value());
  source.vertices[0].pos[0] = -1.0f;
  CHECK_FALSE(voxel::pack_voxel_mesh(source, {}).has_value());
  source.vertices[0].pos[0] = std::numeric_limits<float>::infinity();
  CHECK_FALSE(voxel::pack_voxel_mesh(source, {}).has_value());
  source.vertices[0].pos[0] = 0.0f;
  source.vertices[0].pos[1] = -65.0f;  // below the section's render-space minimum
  CHECK_FALSE(voxel::pack_voxel_mesh(source, {}).has_value());
  source.vertices[0].pos[1] = 0.0f;
  source.vertices[0].pos[2] = -17.0f;  // render -Z follows the same rule
  CHECK_FALSE(voxel::pack_voxel_mesh(source, {}).has_value());
  source.vertices[0].pos[2] = 0.0f;

  source.vertices[0].uv[1] = 256.0f;
  CHECK_FALSE(voxel::pack_voxel_mesh(source, {}).has_value());
  source.vertices[0].uv[1] = -1.0f;
  CHECK_FALSE(voxel::pack_voxel_mesh(source, {}).has_value());
  source.vertices[0].uv[1] = 0.0f;

  source.vertices[0].normal[0] = 1.0f;
  CHECK_FALSE(voxel::pack_voxel_mesh(source, {}).has_value());
  source.vertices[0].normal[0] = 0.0f;
  source.vertices[0].normal[1] = 0.0f;
  CHECK_FALSE(voxel::pack_voxel_mesh(source, {}).has_value());
}

TEST_CASE("meshing: CPU chunk geometry has valid indices and finite attributes") {
  voxel::World world;
  world.generate(0x4D455348u);
  const auto meshes = world.build_chunk_meshes(4, 4);
  REQUIRE_FALSE(meshes.empty());
  for (const auto& chunk : meshes) {
    CHECK(voxel::render_class_index(chunk.render_class) <
          voxel::kRenderClassCount);
    CHECK(chunk.geometry.vertices.size() % 4 == 0);
    CHECK(chunk.geometry.indices.size() % 6 == 0);
    CHECK_FALSE(chunk.geometry.indices.empty());
    const auto packed = voxel::pack_voxel_mesh(chunk.geometry, {4, 0, 4});
    REQUIRE(packed.has_value());
    CHECK(packed->vertices.size() == chunk.geometry.vertices.size());
    CHECK(packed->indices == chunk.geometry.indices);
    for (const std::uint32_t index : chunk.geometry.indices)
      CHECK(index < chunk.geometry.vertices.size());
    for (const auto& vertex : chunk.geometry.vertices) {
      for (int axis = 0; axis < 3; ++axis) {
        CHECK(std::isfinite(vertex.pos[axis]));
        CHECK(std::isfinite(vertex.normal[axis]));
      }
      CHECK(std::isfinite(vertex.uv[0]));
      CHECK(std::isfinite(vertex.uv[1]));
      CHECK(vertex.tile < voxel::atlas::kTileCount);
    }
  }
  CHECK(world.build_chunk_meshes(-1, 4).empty());
  CHECK(world.build_chunk_meshes(4, voxel::kSeedChunksZ).empty());
}

TEST_CASE("meshing: immutable worker snapshots match live-world output") {
  voxel::World world;
  world.generate(0x51A9u);
  // Exercise both an interior chunk and a world-edge chunk so the halo
  // captures cross-chunk neighbors and out-of-world air correctly.
  constexpr int chunks[][2] = {{0, 0}, {4, 4}, {7, 7}};
  for (const auto& chunk_coord : chunks) {
    const int cx = chunk_coord[0];
    const int cz = chunk_coord[1];
    std::vector<voxel::CpuMeshData> snapshot_tiles;
    const auto snapshot = world.snapshot_chunk(cx, cz, 17);
    CHECK(snapshot.revision == 17);
    voxel::mesh_chunk_snapshot(snapshot, snapshot_tiles);
    std::vector<voxel::CpuMeshData> direct_tiles;
    world.build_chunk_meshes(cx, cz, direct_tiles);
    REQUIRE(snapshot_tiles.size() == direct_tiles.size());
    for (std::size_t tile = 0; tile < direct_tiles.size(); ++tile) {
      CHECK(snapshot_tiles[tile].render_class == direct_tiles[tile].render_class);
      CHECK(snapshot_tiles[tile].vertices.size() == direct_tiles[tile].vertices.size());
      CHECK(snapshot_tiles[tile].indices == direct_tiles[tile].indices);
      REQUIRE(snapshot_tiles[tile].vertices.size() == direct_tiles[tile].vertices.size());
      for (std::size_t v = 0; v < direct_tiles[tile].vertices.size(); ++v) {
        for (int axis = 0; axis < 3; ++axis) {
          CHECK(snapshot_tiles[tile].vertices[v].pos[axis] ==
                doctest::Approx(direct_tiles[tile].vertices[v].pos[axis]));
          CHECK(snapshot_tiles[tile].vertices[v].normal[axis] ==
                doctest::Approx(direct_tiles[tile].vertices[v].normal[axis]));
        }
        CHECK(snapshot_tiles[tile].vertices[v].uv[0] ==
              doctest::Approx(direct_tiles[tile].vertices[v].uv[0]));
        CHECK(snapshot_tiles[tile].vertices[v].uv[1] ==
              doctest::Approx(direct_tiles[tile].vertices[v].uv[1]));
        CHECK(snapshot_tiles[tile].vertices[v].tile ==
              direct_tiles[tile].vertices[v].tile);
        CHECK(snapshot_tiles[tile].vertices[v].ao ==
              direct_tiles[tile].vertices[v].ao);
        CHECK(snapshot_tiles[tile].vertices[v].light ==
              direct_tiles[tile].vertices[v].light);
      }
    }
  }

  // A pair straddling the x=64 chunk seam must see each other through
  // the copied halo; each chunk therefore emits five faces, not six.
  voxel::World seam;
  seam.generate(0x5EAu);
  for (int cx = 3; cx <= 4; ++cx) {
    for (int y = 0; y < voxel::kChunkSizeY; ++y)
      for (int z = 0; z < voxel::kChunkSizeZ; ++z)
        for (int x = 0; x < voxel::kChunkSizeX; ++x)
          (void)seam.set_block(cx * voxel::kChunkSizeX + x, y,
                               48 + z, voxel::Block::air);
  }
  CHECK(seam.set_block(63, 24, 56, voxel::Block::stone));
  CHECK(seam.set_block(64, 24, 56, voxel::Block::stone));
  for (int cx = 3; cx <= 4; ++cx) {
    std::vector<voxel::CpuMeshData> tiles;
    voxel::mesh_chunk_snapshot(seam.snapshot_chunk(cx, 3, 9), tiles);
    std::size_t index_count = 0;
    for (const auto& tile : tiles) index_count += tile.indices.size();
    CHECK(index_count == 5u * 6u);
  }
}

TEST_CASE("meshing: exposed faces are classified once and greedily grouped by texture") {
  voxel::World uninitialized;
  CHECK(uninitialized.build_chunk_meshes(0, 0).empty());

  voxel::World world;
  world.generate(0xFACE71E1u);

  constexpr int cx = 4;
  constexpr int cz = 4;
  constexpr int ox = cx * voxel::kChunkSizeX;
  constexpr int oz = cz * voxel::kChunkSizeZ;
  const auto clear_chunk = [&] {
    for (int y = 0; y < voxel::kChunkSizeY; ++y) {
      for (int z = 0; z < voxel::kChunkSizeZ; ++z) {
        for (int x = 0; x < voxel::kChunkSizeX; ++x) {
          (void)world.set_block(ox + x, y, oz + z, voxel::Block::air);
        }
      }
    }
  };

  // Grass's bottom and dirt's bottom both use tile 1. The blocks touch
  // horizontally, so their coplanar faces should become one greedy quad.
  clear_chunk();
  constexpr int x = ox + 7;
  constexpr int y = 24;
  constexpr int z = oz + 7;
  CHECK(world.set_block(x, y, z, voxel::Block::grass));
  CHECK(world.set_block(x + 1, y, z, voxel::Block::dirt));
  const auto mixed = world.build_chunk_meshes(cx, cz);

  const voxel::ChunkMeshData* opaque = nullptr;
  for (const auto& mesh : mixed) {
    if (mesh.render_class == voxel::RenderClass::opaque) opaque = &mesh;
  }
  REQUIRE(opaque != nullptr);
  CHECK(opaque->geometry.vertices.size() == 9u * 4u);
  CHECK(opaque->geometry.indices.size() == 9u * 6u);
  std::size_t tile1_quads = 0;
  for (std::size_t quad = 0; quad < opaque->geometry.vertices.size() / 4;
       ++quad) {
    if (opaque->geometry.vertices[quad * 4].tile == 1) ++tile1_quads;
  }
  CHECK(tile1_quads == 5u);

  // Water emits its top and exposed side faces, but not its underside.
  clear_chunk();
  CHECK(world.set_block(x, y, z, voxel::Block::water));
  const auto water = world.build_chunk_meshes(cx, cz);
  REQUIRE(water.size() == 1u);
  CHECK(water[0].render_class == voxel::RenderClass::liquid);
  CHECK(water[0].geometry.vertices.size() == 5u * 4u);
  CHECK(water[0].geometry.indices.size() == 5u * 6u);
  for (const auto& vertex : water[0].geometry.vertices) {
    CHECK(vertex.tile == 7);
  }
}

TEST_CASE("meshing AO: known four-corner occlusion and reserved light") {
  using voxel::meshing::face_lighting;
  voxel::ChunkMeshSnapshot snapshot{};
  const auto put = [&](int x, int y, int z, voxel::Block block = voxel::Block::stone) {
    snapshot.blocks[voxel::ChunkMeshSnapshot::index(x, y, z)] = block;
  };
  put(7, 8, 9);

  auto lighting = face_lighting(snapshot, 0, 7, 8, 9);
  CHECK(lighting.ao == std::array<std::uint8_t, 4>{3, 3, 3, 3});
  CHECK(lighting.light == std::array<std::uint8_t, 4>{0, 0, 0, 0});

  // Top-face U is +X and V is -Z. One -U side darkens corners 00/01.
  put(6, 9, 9);
  lighting = face_lighting(snapshot, 0, 7, 8, 9);
  CHECK(lighting.ao == std::array<std::uint8_t, 4>{2, 3, 3, 2});

  // The diagonal adds one more occlusion at 00, independently of the -V side.
  put(6, 9, 10);
  lighting = face_lighting(snapshot, 0, 7, 8, 9);
  CHECK(lighting.ao == std::array<std::uint8_t, 4>{1, 3, 3, 2});

  // With both sides present the corner is zero even without the diagonal.
  snapshot.blocks[voxel::ChunkMeshSnapshot::index(6, 9, 10)] = voxel::Block::air;
  put(7, 9, 10);
  lighting = face_lighting(snapshot, 0, 7, 8, 9);
  CHECK(lighting.ao == std::array<std::uint8_t, 4>{0, 2, 3, 2});
  put(6, 9, 10);
  CHECK(face_lighting(snapshot, 0, 7, 8, 9).ao ==
        std::array<std::uint8_t, 4>{0, 2, 3, 2});

  // Diagonal-only occlusion is AO2, not the forced-zero two-side case.
  snapshot.blocks[voxel::ChunkMeshSnapshot::index(6, 9, 9)] = voxel::Block::air;
  snapshot.blocks[voxel::ChunkMeshSnapshot::index(7, 9, 10)] = voxel::Block::air;
  CHECK(face_lighting(snapshot, 0, 7, 8, 9).ao ==
        std::array<std::uint8_t, 4>{2, 3, 3, 3});

  for (const voxel::Block block : {voxel::Block::glass, voxel::Block::leaves,
                                   voxel::Block::ice, voxel::Block::water}) {
    snapshot.blocks[voxel::ChunkMeshSnapshot::index(6, 9, 10)] = block;
    CAPTURE(static_cast<int>(block));
    CHECK(face_lighting(snapshot, 0, 7, 8, 9).ao ==
          std::array<std::uint8_t, 4>{3, 3, 3, 3});
  }
}

TEST_CASE("meshing AO: section corners use exactly the copied border halo") {
  for (const auto& source : {std::array<int, 3>{0, 0, 0},
                             std::array<int, 3>{15, 0, 15},
                             std::array<int, 3>{15, 63, 15}}) {
    for (const int fi : {0, 1}) {
      CAPTURE(source[0]);
      CAPTURE(source[1]);
      CAPTURE(source[2]);
      CAPTURE(fi);
      voxel::ChunkMeshSnapshot snapshot{};
      snapshot.cx = -2;
      snapshot.cy = source[1] == 63 ? 1 : 0;
      snapshot.cz = -3;
      const auto put = [&](int x, int y, int z) {
        snapshot.blocks[voxel::ChunkMeshSnapshot::index(x, y, z)] =
            voxel::Block::stone;
      };
      put(source[0], source[1], source[2]);
      const auto& face = voxel::meshing::kFaces[fi];
      const int exterior[3] = {source[0] + face.dx, source[1] + face.dy,
                               source[2] + face.dz};
      // Corner 00 is (-U,-V). All three probes are on the exterior plane;
      // at a source-section corner they exercise both negative/positive halo
      // axes, including the diagonal cell.
      const int u[3] = {static_cast<int>(voxel::meshing::kUVB[fi][0][0]),
                        static_cast<int>(voxel::meshing::kUVB[fi][0][1]),
                        static_cast<int>(voxel::meshing::kUVB[fi][0][2])};
      const int v[3] = {static_cast<int>(voxel::meshing::kUVB[fi][1][0]),
                        static_cast<int>(voxel::meshing::kUVB[fi][1][1]),
                        static_cast<int>(voxel::meshing::kUVB[fi][1][2])};
      for (int probe = 0; probe < 3; ++probe) {
        const int du = probe == 1 ? 0 : -1;
        const int dv = probe == 0 ? 0 : -1;
        put(exterior[0] + du * u[0] + dv * v[0],
            exterior[1] + du * u[1] + dv * v[1],
            exterior[2] + du * u[2] + dv * v[2]);
      }
      const auto lighting =
          voxel::meshing::face_lighting(snapshot, fi, source[0], source[1], source[2]);
      CHECK(lighting.ao[0] == 0);
      CHECK(lighting.light == std::array<std::uint8_t, 4>{0, 0, 0, 0});
    }
  }
}

TEST_CASE("meshing AO: greedy keys preserve flat planes and split gradients") {
  const auto top_quads = [](const std::vector<voxel::CpuMeshData>& meshes,
                            float render_y) {
    std::vector<std::array<voxel::CpuMeshVertex, 4>> quads;
    for (const auto& mesh : meshes) {
      REQUIRE(mesh.vertices.size() % 4 == 0);
      for (std::size_t q = 0; q < mesh.vertices.size() / 4; ++q) {
        const auto* vertices = &mesh.vertices[q * 4];
        if (vertices[0].normal[1] == -1.0f && vertices[0].pos[1] == render_y) {
          std::array<voxel::CpuMeshVertex, 4> quad{};
          std::copy_n(vertices, 4, quad.begin());
          quads.push_back(quad);
        }
      }
    }
    return quads;
  };
  const auto plane = [](int occluders) {
    voxel::ChunkMeshSnapshot snapshot{};
    const auto put = [&](int x, int y, int z) {
      snapshot.blocks[voxel::ChunkMeshSnapshot::index(x, y, z)] =
          voxel::Block::stone;
    };
    for (int x = 6; x <= 7; ++x) put(x, 8, 9);
    if (occluders == 1) put(5, 9, 9);
    if (occluders == 2) {
      for (int x = 5; x <= 8; ++x) {
        put(x, 9, 8);
        put(x, 9, 10);
      }
    }
    std::vector<voxel::CpuMeshData> meshes;
    voxel::mesh_chunk_snapshot(snapshot, meshes);
    return meshes;
  };

  const auto flat = top_quads(plane(0), -9.0f);
  REQUIRE(flat.size() == 1);
  constexpr float expected[4][3] = {
      {6, -9, -10}, {8, -9, -10}, {8, -9, -9}, {6, -9, -9}};
  constexpr float expected_uv[4][2] = {{0, 1}, {2, 1}, {2, 0}, {0, 0}};
  for (int corner = 0; corner < 4; ++corner) {
    for (int axis = 0; axis < 3; ++axis)
      CHECK(flat[0][corner].pos[axis] == expected[corner][axis]);
    for (int axis = 0; axis < 2; ++axis)
      CHECK(flat[0][corner].uv[axis] == expected_uv[corner][axis]);
    CHECK(flat[0][corner].ao == 3);
    CHECK(flat[0][corner].light == 0);
  }

  const auto split = top_quads(plane(1), -9.0f);
  REQUIRE(split.size() == 2);
  CHECK(split[0][0].ao == 2);
  CHECK(split[0][1].ao == 3);
  CHECK(split[0][2].ao == 3);
  CHECK(split[0][3].ao == 2);
  for (int corner = 0; corner < 4; ++corner) CHECK(split[1][corner].ao == 3);

  // Parallel walls give both source faces uniform AO1 (one V side plus its
  // diagonal at every corner). Equal non-default signatures still merge.
  const auto shaded = top_quads(plane(2), -9.0f);
  REQUIRE(shaded.size() == 1);
  for (int corner = 0; corner < 4; ++corner) CHECK(shaded[0][corner].ao == 1);

  voxel::meshing::FaceLighting left;
  left.ao = {2, 2, 2, 2};
  left.light = {7, 7, 7, 7};
  auto right = left;
  CHECK(voxel::meshing::uniform_lighting(left));
  CHECK(voxel::meshing::same_lighting(left, right));
  right.ao[2] = 1;
  CHECK_FALSE(voxel::meshing::same_lighting(left, right));
  CHECK_FALSE(voxel::meshing::uniform_lighting(right));
  right = left;
  right.light[3] = 8;
  CHECK_FALSE(voxel::meshing::same_lighting(left, right));
  CHECK_FALSE(voxel::meshing::uniform_lighting(right));
}

TEST_CASE("meshing AO: edits invalidate diagonal and vertical resident sections") {
  voxel::World world;
  for (int cz = -1; cz <= 1; ++cz)
    for (int cx = -1; cx <= 1; ++cx) (void)world.load_chunk(cx, cz);

  const auto contains = [](const std::vector<voxel::SectionCoord>& sections,
                           int x, int y, int z) {
    for (const auto& section : sections)
      if (section.x == x && section.y == y && section.z == z) return true;
    return false;
  };
  auto sections = voxel::mesh_sections_for_edit(world, 0, 64, 0);
  REQUIRE(sections.size() == 8);
  for (int cy = 0; cy <= 1; ++cy)
    for (int cz = -1; cz <= 0; ++cz)
      for (int cx = -1; cx <= 0; ++cx) CHECK(contains(sections, cx, cy, cz));

  sections = voxel::mesh_sections_for_edit(world, -1, 63, -1);
  REQUIRE(sections.size() == 8);
  CHECK(contains(sections, -1, 0, -1));
  CHECK(contains(sections, 0, 1, 0));
  CHECK(contains(sections, -1, 1, 0));
  CHECK(contains(sections, 0, 0, -1));

  CHECK(voxel::mesh_sections_for_edit(world, 5, 70, 6).size() == 1);
  CHECK(voxel::mesh_sections_for_edit(world, 0, 70, 5).size() == 2);
  REQUIRE(world.unload_chunk(-1, -1));
  CHECK(voxel::mesh_sections_for_edit(world, 0, 64, 0).size() == 6);
}

TEST_CASE("meshing: cut-out blocks preserve opaque neighbor faces") {
  voxel::World world;
  world.generate(0xC070u);
  constexpr int cx = 4, cz = 4;
  constexpr int ox = cx * voxel::kChunkSizeX;
  constexpr int oz = cz * voxel::kChunkSizeZ;
  constexpr int x = ox + 7, y = 30, z = oz + 7;
  for (int yy = 0; yy < voxel::kChunkSizeY; ++yy)
    for (int zz = 0; zz < voxel::kChunkSizeZ; ++zz)
      for (int xx = 0; xx < voxel::kChunkSizeX; ++xx)
        (void)world.set_block(ox + xx, yy, oz + zz, voxel::Block::air);

  const auto face_count = [&](int tile) {
    std::size_t faces = 0;
    for (const auto& mesh : world.build_chunk_meshes(cx, cz)) {
      for (std::size_t quad = 0; quad < mesh.geometry.vertices.size() / 4;
           ++quad) {
        if (mesh.geometry.vertices[quad * 4].tile == tile) ++faces;
      }
    }
    return faces;
  };

  // Opaque stone keeps its interface face; the cut-out block's hidden
  // face against stone is removed.
  REQUIRE(world.set_block(x, y, z, voxel::Block::stone));
  REQUIRE(world.set_block(x + 1, y, z, voxel::Block::glass));
  CHECK(face_count(3) == 6u);
  CHECK(face_count(11) == 5u);

  // The same rule applies to foliage.
  (void)world.set_block(x, y, z, voxel::Block::air);
  (void)world.set_block(x + 1, y, z, voxel::Block::air);
  REQUIRE(world.set_block(x, y, z, voxel::Block::stone));
  REQUIRE(world.set_block(x + 1, y, z, voxel::Block::leaves));
  CHECK(face_count(3) == 6u);
  CHECK(face_count(12) == 5u);

  // Ice is cut-out like glass (RenderClass, not a shared tile: the
  // shipped asset set gives ice its own tile, slot 18) and therefore
  // follows the same cut-out rule on its own tile.
  (void)world.set_block(x + 1, y, z, voxel::Block::air);
  REQUIRE(world.set_block(x + 1, y, z, voxel::Block::ice));
  const int ice_tile = voxel::atlas::kTileFor
      [static_cast<std::size_t>(voxel::Block::ice)][0];
  CHECK(ice_tile == 18);
  CHECK(face_count(3) == 6u);
  CHECK(face_count(ice_tile) == 5u);
}

namespace {

using OcclusionSnapshot = voxel::BasicChunkMeshSnapshot<4>;

void fill_occlusion_snapshot(OcclusionSnapshot& snapshot,
                             voxel::Block block = voxel::Block::stone) {
  for (int y = 0; y < OcclusionSnapshot::kSizeY; ++y)
    for (int z = 0; z < voxel::kChunkSizeZ; ++z)
      for (int x = 0; x < voxel::kChunkSizeX; ++x)
        snapshot.blocks[OcclusionSnapshot::index(x, y, z)] = block;
}

void carve_occlusion_cell(OcclusionSnapshot& snapshot, int x, int y, int z,
                          voxel::Block block = voxel::Block::air) {
  snapshot.blocks[OcclusionSnapshot::index(x, y, z)] = block;
}

}  // namespace

TEST_CASE("occlusion builder: air, solid and transparent sections") {
  using voxel::occlusion::build_section_visibility;
  using voxel::occlusion::face_bit;
  OcclusionSnapshot snapshot;
  auto visibility = build_section_visibility(snapshot);
  CHECK(visibility.open_faces == 63);
  CHECK(voxel::occlusion::exposed_surface(visibility));
  for (int face = 0; face < 6; ++face) {
    CHECK(visibility.connections[static_cast<std::size_t>(face)] == 63);
  }

  fill_occlusion_snapshot(snapshot);
  visibility = build_section_visibility(snapshot);
  CHECK(visibility.open_faces == 0);
  CHECK(!voxel::occlusion::exposed_surface(visibility));
  for (const auto connections : visibility.connections) CHECK(connections == 0);

  fill_occlusion_snapshot(snapshot, voxel::Block::glass);
  visibility = build_section_visibility(snapshot);
  CHECK(visibility.open_faces == 63);
  carve_occlusion_cell(snapshot, 2, 2, 2, voxel::Block::stone);
  visibility = build_section_visibility(snapshot);
  CHECK(visibility.open_faces == 63);
  CHECK((visibility.open_faces & face_bit(0)) != 0);
}

TEST_CASE("occlusion builder: straight, bent, disconnected and vertical tunnels") {
  using voxel::occlusion::build_section_visibility;
  using voxel::occlusion::face_bit;
  OcclusionSnapshot straight;
  fill_occlusion_snapshot(straight);
  for (int x = 0; x < voxel::kChunkSizeX; ++x) {
    carve_occlusion_cell(straight, x, 1, 1);
  }
  auto visibility = build_section_visibility(straight);
  constexpr std::uint8_t x_faces = face_bit(2) | face_bit(3);
  CHECK(visibility.open_faces == x_faces);
  CHECK(visibility.connections[3] == x_faces);
  CHECK(visibility.connections[2] == x_faces);
  CHECK(visibility.connections[0] == 0);

  OcclusionSnapshot bent;
  fill_occlusion_snapshot(bent);
  for (int x = 0; x <= 8; ++x) carve_occlusion_cell(bent, x, 1, 1);
  for (int z = 1; z < voxel::kChunkSizeZ; ++z) {
    carve_occlusion_cell(bent, 8, 1, z);
  }
  visibility = build_section_visibility(bent);
  constexpr std::uint8_t bent_faces = face_bit(3) | face_bit(4);
  CHECK(visibility.open_faces == bent_faces);
  CHECK(visibility.connections[3] == bent_faces);
  CHECK(visibility.connections[4] == bent_faces);
  CHECK(visibility.connections[2] == 0);

  OcclusionSnapshot disconnected;
  fill_occlusion_snapshot(disconnected);
  for (int x = 0; x < voxel::kChunkSizeX; ++x) {
    if (x != 8) carve_occlusion_cell(disconnected, x, 1, 1);
  }
  visibility = build_section_visibility(disconnected);
  CHECK(visibility.open_faces == x_faces);
  CHECK(visibility.connections[3] == face_bit(3));
  CHECK(visibility.connections[2] == face_bit(2));

  OcclusionSnapshot vertical;
  fill_occlusion_snapshot(vertical);
  for (int y = 0; y < OcclusionSnapshot::kSizeY; ++y) {
    carve_occlusion_cell(vertical, 1, y, 1, voxel::Block::water);
  }
  visibility = build_section_visibility(vertical);
  constexpr std::uint8_t y_faces = face_bit(0) | face_bit(1);
  CHECK(visibility.open_faces == y_faces);
  CHECK(visibility.connections[0] == y_faces);
  CHECK(visibility.connections[1] == y_faces);
}

TEST_CASE("occlusion flood: enclosed, leaky and solid-frontier sections") {
  using voxel::SectionCoord;
  using voxel::occlusion::FloodScratch;
  using voxel::occlusion::SectionMap;
  using voxel::occlusion::SectionVisibility;
  using voxel::occlusion::build_section_visibility;
  using voxel::occlusion::face_bit;
  using voxel::occlusion::flood_visible_sections;
  using voxel::occlusion::visited;

  OcclusionSnapshot enclosed_snapshot;
  fill_occlusion_snapshot(enclosed_snapshot);
  carve_occlusion_cell(enclosed_snapshot, 2, 2, 2);
  const SectionVisibility enclosed = build_section_visibility(enclosed_snapshot);
  CHECK(enclosed.open_faces == 0);
  SectionMap sections;
  sections.emplace(SectionCoord{0, 0, 0}, enclosed);
  sections.emplace(SectionCoord{1, 0, 0}, SectionVisibility{});
  sections.emplace(SectionCoord{0, 0, 1}, SectionVisibility{});
  FloodScratch scratch;
  REQUIRE(flood_visible_sections(sections, {0, 0, 0}, scratch));
  CHECK(scratch.visited == 1);
  CHECK(visited(sections, {0, 0, 0}, scratch));
  CHECK(!visited(sections, {1, 0, 0}, scratch));
  CHECK(!visited(sections, {0, 0, 1}, scratch));

  OcclusionSnapshot tunnel_snapshot;
  fill_occlusion_snapshot(tunnel_snapshot);
  for (int x = 0; x < voxel::kChunkSizeX; ++x) {
    carve_occlusion_cell(tunnel_snapshot, x, 1, 1);
  }
  const SectionVisibility tunnel = build_section_visibility(tunnel_snapshot);
  sections.clear();
  sections.emplace(SectionCoord{-1, 0, 0}, SectionVisibility{});
  sections.emplace(SectionCoord{0, 0, 0}, tunnel);
  sections.emplace(SectionCoord{1, 0, 0}, SectionVisibility{});
  sections.emplace(SectionCoord{0, 0, 1}, SectionVisibility{});
  REQUIRE(flood_visible_sections(sections, {0, 0, 0}, scratch));
  CHECK(scratch.visited == 3);
  CHECK(visited(sections, {-1, 0, 0}, scratch));
  CHECK(visited(sections, {1, 0, 0}, scratch));
  CHECK(!visited(sections, {0, 0, 1}, scratch));
  const std::size_t retained_capacity = scratch.queue.capacity();
  const std::uint64_t epoch = scratch.epoch;
  REQUIRE(flood_visible_sections(sections, {0, 0, 0}, scratch));
  CHECK(scratch.visited == 3);
  CHECK(scratch.epoch == epoch + 1);
  CHECK(scratch.queue.capacity() == retained_capacity);

  scratch.epoch = std::numeric_limits<std::uint64_t>::max();
  REQUIRE(flood_visible_sections(sections, {0, 0, 0}, scratch));
  CHECK(scratch.epoch == 1);
  CHECK(scratch.visited == 3);
  CHECK(scratch.queue.capacity() == retained_capacity);

  sections.erase(SectionCoord{1, 0, 0});
  CHECK(!flood_visible_sections(sections, {0, 0, 0}, scratch));
  CHECK(!flood_visible_sections(sections, {9, 0, 9}, scratch));
}

TEST_CASE("occlusion flood: independent entries and vertical connections") {
  using voxel::SectionCoord;
  using voxel::occlusion::FloodScratch;
  using voxel::occlusion::SectionMap;
  using voxel::occlusion::SectionVisibility;
  using voxel::occlusion::face_bit;
  using voxel::occlusion::flood_visible_sections;
  using voxel::occlusion::visited;
  const auto summary = [](std::uint8_t open, int entry, std::uint8_t exits) {
    SectionVisibility result;
    result.open_faces = open;
    if (entry >= 0) {
      result.connections[static_cast<std::size_t>(entry)] = exits;
    }
    return result;
  };

  SectionMap sections;
  sections.emplace(SectionCoord{0, 0, 0},
                   summary(face_bit(2) | face_bit(4), -1, 0));
  sections.emplace(SectionCoord{1, 0, 0},
                   summary(face_bit(3) | face_bit(4), 3,
                           face_bit(3) | face_bit(4)));
  sections.emplace(SectionCoord{0, 0, 1},
                   summary(face_bit(2) | face_bit(5), 5,
                           face_bit(2) | face_bit(5)));
  sections.emplace(SectionCoord{1, 0, 1}, SectionVisibility{});
  SectionVisibility& junction = sections.at(SectionCoord{1, 0, 1});
  junction.open_faces = face_bit(2) | face_bit(3) | face_bit(4) | face_bit(5);
  junction.connections[5] = face_bit(2) | face_bit(5);
  junction.connections[3] = face_bit(3) | face_bit(4);
  sections.emplace(SectionCoord{2, 0, 1}, SectionVisibility{});
  sections.emplace(SectionCoord{1, 0, 2}, SectionVisibility{});
  FloodScratch scratch;
  REQUIRE(flood_visible_sections(sections, {0, 0, 0}, scratch));
  CHECK(scratch.visited == 6);
  CHECK(visited(sections, {2, 0, 1}, scratch));
  CHECK(visited(sections, {1, 0, 2}, scratch));

  OcclusionSnapshot vertical_snapshot;
  fill_occlusion_snapshot(vertical_snapshot);
  for (int y = 0; y < OcclusionSnapshot::kSizeY; ++y) {
    carve_occlusion_cell(vertical_snapshot, 1, y, 1);
  }
  sections.clear();
  sections.emplace(SectionCoord{0, 0, 0},
                   voxel::occlusion::build_section_visibility(vertical_snapshot));
  sections.emplace(SectionCoord{0, 1, 0}, SectionVisibility{});
  REQUIRE(flood_visible_sections(sections, {0, 0, 0}, scratch));
  CHECK(scratch.visited == 2);
  CHECK(visited(sections, {0, 1, 0}, scratch));
}

TEST_CASE("occlusion renderer: disabled, exposed and blocked-camera fallback") {
  voxel::World world;
  (void)world.load_chunk(0, 0);
  ws::jobs::JobSystem jobs;
  voxel::VoxelRenderer renderer{jobs};
  renderer.rebuild_chunk(world, 0, 0, 0);
  ws::ui::r2d::Camera3D camera{};
  camera.eye[0] = 2.5f;
  camera.eye[1] = -2.5f;
  camera.eye[2] = -2.5f;

  renderer.refresh_occlusion(nullptr, camera);
  CHECK(renderer.occlusion_stats().status ==
        voxel::VoxelRenderer::OcclusionStatus::disabled);
  renderer.refresh_occlusion(&world, camera);
  CHECK(renderer.occlusion_stats().status ==
        voxel::VoxelRenderer::OcclusionStatus::exposed);
  REQUIRE(world.set_block(2, 2, 2, voxel::Block::stone));
  renderer.refresh_occlusion(&world, camera);
  CHECK(renderer.occlusion_stats().status ==
        voxel::VoxelRenderer::OcclusionStatus::camera_blocked);
  renderer.set_occlusion_enabled(false);
  renderer.refresh_occlusion(&world, camera);
  CHECK(renderer.occlusion_stats().status ==
        voxel::VoxelRenderer::OcclusionStatus::disabled);
}

TEST_CASE("meshing: mixed materials produce one exact mesh per render class") {
  voxel::ChunkMeshSnapshot snapshot{};
  const std::size_t center = voxel::ChunkMeshSnapshot::index(7, 8, 9);
  snapshot.blocks[center] = voxel::Block::stone;
  snapshot.blocks[voxel::ChunkMeshSnapshot::index(8, 8, 9)] =
      voxel::Block::glass;
  snapshot.blocks[voxel::ChunkMeshSnapshot::index(7, 9, 9)] =
      voxel::Block::water;

  std::vector<voxel::CpuMeshData> meshes;
  voxel::mesh_chunk_snapshot(snapshot, meshes);
  REQUIRE(meshes.size() == voxel::kRenderClassCount);
  constexpr int expected_tiles[] = {3, 11, 7};
  for (std::size_t i = 0; i < meshes.size(); ++i) {
    CAPTURE(i);
    CHECK(meshes[i].render_class == static_cast<voxel::RenderClass>(i));
    REQUIRE_FALSE(meshes[i].vertices.empty());
    CHECK(meshes[i].vertices.size() % 4 == 0);
    CHECK(meshes[i].indices.size() == meshes[i].vertices.size() / 4 * 6);
    for (const auto& vertex : meshes[i].vertices) {
      CHECK(vertex.tile == expected_tiles[i]);
    }
  }
}

TEST_CASE("meshing: liquid and cutout ordering is far-to-near with total tie breaks") {
  using ChunkMesh = voxel::VoxelRenderer::ChunkMesh;
  using Entry = voxel::VoxelRenderer::AlphaEntry;
  std::array<ChunkMesh, 7> meshes{};
  meshes[0] = {0, 0, 0, voxel::RenderClass::liquid, {90}, 6};
  meshes[1] = {2, 0, 0, voxel::RenderClass::liquid, {80}, 6};
  meshes[2] = {-1, 0, 0, voxel::RenderClass::liquid, {70}, 6};
  meshes[3] = {0, 0, 0, voxel::RenderClass::liquid, {10}, 6};
  meshes[4] = {0, 0, 0, voxel::RenderClass::liquid, {10}, 6};
  meshes[5] = {0, 0, 0, voxel::RenderClass::liquid, {20}, 6};
  meshes[6] = {1, 0, 0, voxel::RenderClass::cutout, {60}, 6};
  std::vector<Entry> entries{
      {&meshes[0], 0}, {&meshes[1], 1}, {&meshes[2], 2},
      {&meshes[3], 4}, {&meshes[4], 3}, {&meshes[5], 5},
      {&meshes[6], 6}};
  ws::ui::r2d::Camera3D camera{};
  voxel::order_back_to_front(entries, camera);

  // cx=2 is farthest, then cx=1. cx=-1 and cx=0 have equal squared
  // distance about the section centers, so signed section X breaks the tie.
  REQUIRE(entries.size() == 7);
  CHECK(entries[0].mesh == &meshes[1]);
  CHECK(entries[1].mesh == &meshes[6]);
  CHECK(entries[2].mesh == &meshes[2]);
  // The remaining same-section entries sort by mesh id, then source index.
  CHECK(entries[3].mesh == &meshes[4]);
  CHECK(entries[4].mesh == &meshes[3]);
  CHECK(entries[5].mesh == &meshes[5]);
  CHECK(entries[6].mesh == &meshes[0]);

  const auto expected = entries;
  voxel::order_back_to_front(entries, camera);
  for (std::size_t i = 0; i < entries.size(); ++i) {
    CHECK(entries[i].mesh == expected[i].mesh);
    CHECK(entries[i].index == expected[i].index);
  }
}

TEST_CASE("worldgen: tree crowns extend across chunk boundaries") {
  voxel::World world;
  world.generate(0xC0FFEEu);

  bool found_cross_chunk_crown = false;
  const auto check_x_seams = [&] {
    for (int seam = voxel::kChunkSizeX; seam < voxel::kSeedSizeX;
         seam += voxel::kChunkSizeX) {
      for (int z = 1; z < voxel::kSeedSizeZ - 1; ++z) {
        for (int y = 2; y < voxel::kChunkSizeY - 3; ++y) {
          const auto is_trunk_base = [&](int x) {
            return world.block_at(x, y, z) == voxel::Block::wood &&
                   world.block_at(x, y - 1, z) != voxel::Block::wood;
          };
          if (is_trunk_base(seam - 1) &&
              (world.block_at(seam, y + 2, z) == voxel::Block::leaves ||
               world.block_at(seam, y + 3, z) == voxel::Block::leaves)) {
            return true;
          }
          if (is_trunk_base(seam) &&
              (world.block_at(seam - 1, y + 2, z) == voxel::Block::leaves ||
               world.block_at(seam - 1, y + 3, z) == voxel::Block::leaves)) {
            return true;
          }
        }
      }
    }
    return false;
  };
  const auto check_z_seams = [&] {
    for (int seam = voxel::kChunkSizeZ; seam < voxel::kSeedSizeZ;
         seam += voxel::kChunkSizeZ) {
      for (int x = 1; x < voxel::kSeedSizeX - 1; ++x) {
        for (int y = 2; y < voxel::kChunkSizeY - 3; ++y) {
          const auto is_trunk_base = [&](int z) {
            return world.block_at(x, y, z) == voxel::Block::wood &&
                   world.block_at(x, y - 1, z) != voxel::Block::wood;
          };
          if (is_trunk_base(seam - 1) &&
              (world.block_at(x, y + 2, seam) == voxel::Block::leaves ||
               world.block_at(x, y + 3, seam) == voxel::Block::leaves)) {
            return true;
          }
          if (is_trunk_base(seam) &&
              (world.block_at(x, y + 2, seam - 1) == voxel::Block::leaves ||
               world.block_at(x, y + 3, seam - 1) == voxel::Block::leaves)) {
            return true;
          }
        }
      }
    }
    return false;
  };
  found_cross_chunk_crown = check_x_seams() || check_z_seams();
  CHECK(found_cross_chunk_crown);
}

TEST_CASE("voxel acoustics: six room boundaries become sorted early reflections") {
  voxel::World world;
  world.generate(0xAC0571C5u);

  // Build a deterministic 9x9x9 stone room with an air interior.
  for (int y = 20; y <= 28; ++y) {
    for (int z = 48; z <= 56; ++z) {
      for (int x = 48; x <= 56; ++x) {
        const bool wall = x == 48 || x == 56 ||
                          y == 20 || y == 28 ||
                          z == 48 || z == 56;
        (void)world.set_block(
            x, y, z, wall ? voxel::Block::stone : voxel::Block::air);
      }
    }
  }

  const auto response = voxel::acoustics::room_response(
      world, ws::math::Vec3{52.5f, 24.5f, 52.5f}, 44100);
  REQUIRE(response.count == 6);
  CHECK(response.dry_gain == doctest::Approx(0.92f));
  CHECK(response.wet_gain > 0.0f);
  CHECK(response.wet_gain < 0.36f);
  float combined_gain = 0.0f;
  for (std::size_t i = 0; i < response.count; ++i) {
    combined_gain += response.taps[i].gain;
  }
  CHECK(combined_gain * response.wet_gain <=
        doctest::Approx(0.75f).epsilon(0.001));
  for (std::size_t i = 0; i < response.count; ++i) {
    CHECK(response.taps[i].delay_frames == 900);
    CHECK(response.taps[i].gain > 0.0f);
    CHECK(response.taps[i].gain < 1.0f);
    if (i > 0) {
      CHECK(response.taps[i - 1].delay_frames <=
            response.taps[i].delay_frames);
    }
  }
}


TEST_CASE("async mesher: rapid edits publish only the latest CPU revision") {
  voxel::World world;
  world.generate(0xA51C0u);
  constexpr int cx = 2, cz = 2;
  constexpr int x = cx * voxel::kChunkSizeX + 7;
  constexpr int y = voxel::kChunkSizeY - 3;
  constexpr int z = cz * voxel::kChunkSizeZ + 7;

  ws::jobs::JobSystem jobs;
  voxel::AsyncChunkMesher mesher{jobs};
  for (int i = 0; i < 24; ++i) {
    (void)world.set_block(x, y, z,
        (i & 1) ? voxel::Block::air : voxel::Block::stone);
    mesher.request(world, cx, cz);
  }
  const voxel::Block final_block =
      world.block_at(x, y, z) == voxel::Block::stone
          ? voxel::Block::air : voxel::Block::stone;
  CHECK(world.set_block(x, y, z, final_block));
  mesher.request(world, cx, cz);

  std::vector<voxel::CpuMeshData> expected, actual;
  world.build_chunk_meshes(cx, cz, expected);
  const auto deadline = std::chrono::steady_clock::now() +
                        std::chrono::seconds(5);
  bool received = false;
  float mesh_ms = 0.0f;
  std::uint32_t vertex_count = 0;
  std::uint32_t index_count = 0;
  while (std::chrono::steady_clock::now() < deadline) {
    if (mesher.take_completed(cx, cz, actual, mesh_ms,
                              vertex_count, index_count)) {
      received = true;
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  REQUIRE(received);
  REQUIRE(actual.size() == expected.size());
  std::uint32_t expected_vertices = 0;
  std::uint32_t expected_indices = 0;
  for (const auto& tile : expected) {
    expected_vertices += static_cast<std::uint32_t>(tile.vertices.size());
    expected_indices += static_cast<std::uint32_t>(tile.indices.size());
  }
  CHECK(mesh_ms >= 0.0f);
  CHECK(vertex_count == expected_vertices);
  CHECK(index_count == expected_indices);
  for (std::size_t tile = 0; tile < expected.size(); ++tile) {
    CHECK(actual[tile].indices == expected[tile].indices);
    CHECK(actual[tile].vertices.size() == expected[tile].vertices.size());
  }
  CHECK(mesher.stats().coalesced > 0);
}

TEST_CASE("async mesher: vertical sections have independent job identities") {
  voxel::World world;
  (void)world.load_chunk(0, 0);
  REQUIRE(world.set_block(3, 63, 3, voxel::Block::stone));
  REQUIRE(world.set_block(3, 64, 3, voxel::Block::stone));
  ws::jobs::JobSystem jobs;
  voxel::AsyncChunkMesher mesher{jobs};
  REQUIRE(mesher.request(world, 0, 0, 0));
  REQUIRE(mesher.request(world, 0, 1, 0));
  CHECK(mesher.stats().tracked == 2u);
  CHECK(mesher.has_job(0, 0, 0));
  CHECK(mesher.has_job(0, 1, 0));
  CHECK(mesher.unload(0, 1, 0));
  CHECK_FALSE(mesher.has_job(0, 1, 0));
  CHECK(mesher.has_job(0, 0, 0));

  std::vector<voxel::CpuMeshData> actual, expected;
  world.build_chunk_meshes(0, 0, 0, expected);
  float mesh_ms = 0.0f;
  std::uint32_t vertices = 0, indices = 0;
  const auto deadline = std::chrono::steady_clock::now() +
                        std::chrono::seconds(5);
  bool received = false;
  while (std::chrono::steady_clock::now() < deadline) {
    if (mesher.take_completed(0, 0, 0, actual, mesh_ms, vertices, indices)) {
      received = true;
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  REQUIRE(received);
  REQUIRE(actual.size() == expected.size());
  for (std::size_t tile = 0; tile < actual.size(); ++tile) {
    CHECK(actual[tile].indices == expected[tile].indices);
  }
}

TEST_CASE("async mesher: a newer request invalidates a published result") {
  voxel::World world;
  world.generate(0xA51C1u);
  ws::jobs::JobSystem jobs;
  voxel::AsyncChunkMesher mesher{jobs};
  constexpr int cx = 3, cz = 3;
  mesher.request(world, cx, cz);

  const auto deadline = std::chrono::steady_clock::now() +
                        std::chrono::seconds(5);
  bool completed = false;
  while (std::chrono::steady_clock::now() < deadline) {
    if (mesher.stats().completed != 0) {
      completed = true;
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  REQUIRE(completed);
  const int edit_x = cx * voxel::kChunkSizeX + 4;
  const int edit_z = cz * voxel::kChunkSizeZ + 4;
  const voxel::Block replacement =
      world.block_at(edit_x, 30, edit_z) == voxel::Block::stone
          ? voxel::Block::air : voxel::Block::stone;
  CHECK(world.set_block(edit_x, 30, edit_z, replacement));
  mesher.request(world, cx, cz);

  std::vector<voxel::CpuMeshData> result, expected;
  bool received = false;
  float mesh_ms = 0.0f;
  std::uint32_t vertex_count = 0;
  std::uint32_t index_count = 0;
  const auto latest_deadline = std::chrono::steady_clock::now() +
                               std::chrono::seconds(5);
  while (std::chrono::steady_clock::now() < latest_deadline) {
    if (mesher.take_completed(cx, cz, result, mesh_ms,
                              vertex_count, index_count)) {
      received = true;
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  REQUIRE(received);
  world.build_chunk_meshes(cx, cz, expected);
  REQUIRE(result.size() == expected.size());
  std::uint32_t expected_vertices = 0;
  std::uint32_t expected_indices = 0;
  for (const auto& tile : expected) {
    expected_vertices += static_cast<std::uint32_t>(tile.vertices.size());
    expected_indices += static_cast<std::uint32_t>(tile.indices.size());
  }
  CHECK(mesh_ms >= 0.0f);
  CHECK(vertex_count == expected_vertices);
  CHECK(index_count == expected_indices);
  for (std::size_t tile = 0; tile < expected.size(); ++tile)
    CHECK(result[tile].indices == expected[tile].indices);
}

TEST_CASE("upload budget: carries bytes, caps results, and admits one oversized first") {
  voxel::MeshUploadBudget budget;
  budget.bytes_per_update = 100;
  budget.max_carried_bytes = 250;
  budget.max_results = 2;
  budget.begin_update();
  CHECK(budget.available_bytes == 100);
  CHECK(budget.admit(60));
  CHECK(budget.available_bytes == 40);
  CHECK_FALSE(budget.admit(60));
  CHECK(budget.admit(40));
  CHECK_FALSE(budget.admit(0));  // independent result cap
  budget.begin_update();
  CHECK(budget.available_bytes == 100);
  CHECK(budget.admit(1000));     // explicit oversized-first progress rule
  CHECK(budget.available_bytes == 0);
  budget.begin_update();
  CHECK(budget.admit(10));
  budget.begin_update();
  budget.begin_update();
  budget.begin_update();
  CHECK(budget.available_bytes == 250);
  budget.bytes_per_update = UINT64_MAX;
  budget.begin_update();
  CHECK(budget.available_bytes == 250);  // saturating carry
}

TEST_CASE("async mesher: a ready result waits for byte admission without re-taking") {
  voxel::World world;
  voxel::Chunk& chunk = world.load_chunk(0, 0);
  (void)chunk;
  REQUIRE(world.set_block(2, 2, 2, voxel::Block::stone));
  ws::jobs::JobSystem jobs;
  voxel::AsyncChunkMesher mesher{jobs};
  REQUIRE(mesher.request(world, 0, 0, 0));
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  auto state = voxel::AsyncChunkMesher::CompletionPoll::none;
  while (std::chrono::steady_clock::now() < deadline) {
    state = mesher.poll_completed(0, 0, 0);
    if (state != voxel::AsyncChunkMesher::CompletionPoll::none) break;
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  REQUIRE(state == voxel::AsyncChunkMesher::CompletionPoll::ready);
  const std::uint64_t bytes = mesher.completed_upload_bytes(0, 0, 0);
  CHECK(bytes > 0);
  CHECK(mesher.completed_upload_bytes(0, 0, 0) == bytes);
  CHECK(mesher.poll_completed(0, 0, 0) ==
        voxel::AsyncChunkMesher::CompletionPoll::ready);
  CHECK(mesher.has_job(0, 0, 0));
  CHECK(mesher.stats().completed == 1);
  std::vector<voxel::CpuMeshData> result;
  float mesh_ms = 0;
  std::uint32_t vertices = 0, indices = 0;
  REQUIRE(mesher.take_completed(0, 0, 0, result, mesh_ms, vertices, indices));
  CHECK(mesher.completed_upload_bytes(0, 0, 0) == 0);
  CHECK_FALSE(mesher.has_job(0, 0, 0));
  CHECK(mesher.stats().completed == 0);
}

TEST_CASE("async mesher: a replacement invalidates its unadmitted cached result") {
  voxel::World world;
  (void)world.load_chunk(0, 0);
  REQUIRE(world.set_block(2, 2, 2, voxel::Block::stone));
  ws::jobs::JobSystem jobs;
  voxel::AsyncChunkMesher mesher{jobs};
  REQUIRE(mesher.request(world, 0, 0, 0));
  const auto wait_ready = [&mesher]() {
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < deadline) {
      const auto state = mesher.poll_completed(0, 0, 0);
      if (state == voxel::AsyncChunkMesher::CompletionPoll::ready) return true;
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return false;
  };
  REQUIRE(wait_ready());
  const std::uint64_t first_bytes = mesher.completed_upload_bytes(0, 0, 0);
  CHECK(first_bytes > 0);

  REQUIRE(world.set_block(3, 2, 2, voxel::Block::stone));
  REQUIRE(mesher.request(world, 0, 0, 0));
  CHECK(mesher.stats().stale_discarded == 1);
  CHECK(mesher.completed_upload_bytes(0, 0, 0) == 0);
  REQUIRE(wait_ready());
  std::vector<voxel::CpuMeshData> result;
  float mesh_ms = 0;
  std::uint32_t vertices = 0, indices = 0;
  REQUIRE(mesher.take_completed(0, 0, 0, result, mesh_ms, vertices, indices));
  CHECK(mesher.stats().stale_discarded == 1);
  CHECK(mesher.stats().completed == 0);
}

TEST_CASE("upload budget: an idle renderer performs no upload work") {
  voxel::World world;
  ws::jobs::JobSystem jobs;
  voxel::VoxelRenderer renderer{jobs};
  renderer.set_upload_budget({10, 25, 2, 0, 0});
  for (int update = 0; update < 4; ++update) {
    voxel::perf::FrameTimings timings;
    renderer.process_completed(world, &timings);
    CHECK(timings.upload_bytes == 0);
    CHECK(timings.mesh_jobs == 0);
    CHECK(timings.upload_ms == 0);
  }
  CHECK(renderer.upload_budget().available_bytes == 25);
}

TEST_CASE("async mesher: destruction safely joins pending workers") {
  voxel::World world;
  world.generate(0xA51C2u);
  {
    ws::jobs::JobSystem jobs;
    voxel::AsyncChunkMesher mesher{jobs};
    for (int cz = 0; cz < voxel::kSeedChunksZ; ++cz)
      for (int cx = 0; cx < voxel::kSeedChunksX; ++cx)
        mesher.request(world, cx, cz);
    CHECK(mesher.stats().queued <= voxel::AsyncChunkMesher::kQueueCapacity);
    const std::size_t tracked = mesher.stats().tracked;
    CHECK(mesher.unload(0, 0));
    CHECK(mesher.stats().tracked == tracked - 1);
    CHECK_FALSE(mesher.has_job(0, 0));
    CHECK_FALSE(mesher.unload(0, 0));
  }
  CHECK(true);
}

TEST_CASE("game state: the transition table is pinned") {
  using voxel::game::GameState;
  using SM = voxel::game::StateMachine;

  // Construction starts at the title screen.
  SM sm;
  CHECK(sm.current() == GameState::EntryMenu);
  CHECK(sm.modal_ui());
  CHECK_FALSE(sm.gameplay_input());

  // enter_world is the only way out of EntryMenu (bench/terrain runs).

  sm.enter_world();
  CHECK(sm.current() == GameState::Playing);
  CHECK_FALSE(sm.modal_ui());
  CHECK(sm.gameplay_input());
  // enter_world from play is a no-op (never re-enters).
  sm.enter_world();
  CHECK(sm.current() == GameState::Playing);

  // esc toggles the pause overlay; P opens settings and remembers
  // where to close back to.
  sm.esc_pressed();
  CHECK(sm.current() == GameState::Paused);
  CHECK(sm.modal_ui());
  // The original P handler gated on "!paused" - the pause menu owns the
  // whole screen, so P cannot open settings over it.
  sm.toggle_settings();
  CHECK(sm.current() == GameState::Paused);
  sm.esc_pressed();
  CHECK(sm.current() == GameState::Playing);
  // Settings opened from play returns to play (P again closes it).
  sm.toggle_settings();
  CHECK(sm.current() == GameState::Settings);
  sm.toggle_settings();
  CHECK(sm.current() == GameState::Playing);

  // E/C open the panels from play and are mutually exclusive.
  sm.toggle_inventory();
  CHECK(sm.current() == GameState::Inventory);
  sm.toggle_crafting();  // C from inventory switches to crafting
  CHECK(sm.current() == GameState::Crafting);
  sm.toggle_inventory();  // and E switches back
  CHECK(sm.current() == GameState::Inventory);
  sm.toggle_inventory();  // E again closes to play
  CHECK(sm.current() == GameState::Playing);
  sm.toggle_crafting();
  sm.toggle_crafting();
  CHECK(sm.current() == GameState::Playing);

  // Settings remembers the inventory it was opened over (P works in
  // every non-paused gameplay screen; esc returns to it).
  sm.toggle_inventory();
  sm.toggle_settings();
  CHECK(sm.current() == GameState::Settings);
  sm.esc_pressed();
  CHECK(sm.current() == GameState::Inventory);

  // The pause menu's resume lands on play from anywhere but the title.
  sm.resume();
  CHECK(sm.current() == GameState::Playing);
  sm.to_entry_menu();
  CHECK(sm.current() == GameState::EntryMenu);
  sm.resume();  // the title screen is not resumable
  CHECK(sm.current() == GameState::EntryMenu);

  // Pause and the entry screen ignore the E/C/P transitions.
  SM fresh;
  fresh.toggle_inventory();
  CHECK(fresh.current() == GameState::EntryMenu);
  fresh.toggle_crafting();
  CHECK(fresh.current() == GameState::EntryMenu);
  fresh.toggle_settings();
  CHECK(fresh.current() == GameState::EntryMenu);
  fresh.esc_pressed();
  CHECK(fresh.current() == GameState::EntryMenu);
}
