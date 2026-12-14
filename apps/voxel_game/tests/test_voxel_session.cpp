// apps/voxel_game - test_voxel_session.cpp: the headless session suite
// (T1.3).
//
// The gameplay session (T1.2's extraction) driven by scripted intents -
// the same struct the shell feeds it from the mapper - with no window
// and no GPU: walk, jump, mine, place, craft, plus the input seam's
// raw-key-to-intent translation and the menus' engine-free click
// resolution. Everything here runs on the session's own world state,
// so the assertions read exactly what a player would observe.
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <cmath>
#include <cstddef>
#include <limits>
#include <vector>

#include "accessibility.hpp"
#include "captions.hpp"
#include "gameplay_session.hpp"
#include "hud.hpp"
#include "input_mapper.hpp"
#include "menus.hpp"
#include "ui_theme.hpp"
#include "world.hpp"

using voxel::Block;
using voxel::Item;
using voxel::session::Session;

namespace {

// A scripted frame: one tick's intents, built like the shell builds
// them (the mapper's output shape).
voxel::input::Intents idle() { return {}; }

voxel::input::Intents holding(bool forward = false, bool jump = false) {
  voxel::input::Intents out{};
  out.move.forward = forward;
  out.move.jump = jump;
  return out;
}

// Look straight down: one big positive look_dy clamps the pitch to
// the floor (the same convention the mouse path delivers - screen y
// down is looking down).
voxel::input::Intents aiming_down(bool mine_held = false) {
  voxel::input::Intents out{};
  out.move.look_dy = 1000.0f;
  out.mine_held = mine_held;
  return out;
}

// A 1x60s second's worth of fixed-step frames at 60 Hz.
constexpr float kTick = 1.0f / 60.0f;

void settle(Session& session, int ticks = 180) {
  for (int i = 0; i < ticks; ++i) session.tick(idle(), kTick);
}

}  // namespace

TEST_CASE("session: exact progress restore replaces starters and advances time") {
  Session session;
  voxel::Inventory saved;
  saved.mutable_slot(0) = {Item::iron_pickaxe, 1, 23};
  saved.mutable_slot(1) = {Item::glass, 7, 0};
  saved.mutable_slot(26) = {Item::coal, 64, 0};
  REQUIRE(session.restore_progress(saved, 7, 912.5));
  CHECK(session.hotbar() == 7);
  CHECK(session.game_time_seconds() == 912.5);
  for (std::size_t i = 0; i < voxel::kInventorySize; ++i) {
    CHECK(session.inventory().slot(i).item == saved.slot(i).item);
    CHECK(session.inventory().slot(i).count == saved.slot(i).count);
    CHECK(session.inventory().slot(i).wear == saved.slot(i).wear);
  }
  CHECK(session.inventory().slot(2).empty());  // starter stone did not merge
  session.tick(idle(), kTick);
  CHECK(session.game_time_seconds() == doctest::Approx(912.5 + kTick));
  const double before = session.game_time_seconds();
  CHECK_FALSE(session.restore_progress(saved, 9, 1.0));
  CHECK(session.game_time_seconds() == before);
  CHECK(session.hotbar() == 7);
}

TEST_CASE("session: saved pose requires a clear resident collision volume") {
  Session session;
  session.world().reset_empty();
  (void)session.world().load_chunk(0, 0);
  for (int z = 0; z < 8; ++z) {
    for (int x = 0; x < 8; ++x) {
      REQUIRE(session.world().set_block(x, 0, z, Block::stone));
    }
  }
  session.spawn_at(2, 1, 2);
  const ws::physics3d::CharacterPose restored{
      {4.5f, 1.0f + session.player().tuning_half_height(), 4.5f},
      {1.25f, -0.5f, 2.0f}, 7.25f, -1.125f};
  REQUIRE(session.restore_player_pose(restored));
  const auto actual = session.player().pose();
  CHECK(actual.position.x == restored.position.x);
  CHECK(actual.position.y == restored.position.y);
  CHECK(actual.velocity.y == restored.velocity.y);
  CHECK(actual.yaw_radians == restored.yaw_radians);
  CHECK(actual.pitch_radians == restored.pitch_radians);

  REQUIRE(session.world().set_block(4, 1, 4, Block::stone));
  CHECK_FALSE(session.restore_player_pose(restored));
  CHECK(session.player().position().x == actual.position.x);

  const ws::physics3d::CharacterPose unloaded{
      {100.5f, restored.position.y, 4.5f}, {}, 0.0f, 0.0f};
  CHECK_FALSE(session.restore_player_pose(unloaded));
  CHECK(session.player().position().x == actual.position.x);
}

TEST_CASE("session: the starter supplies and hotbar selection") {
  Session session;
  CHECK(session.inventory().slot(0).item == Item::grass);
  CHECK(session.inventory().slot(0).count == 32);
  CHECK(session.inventory().slot(2).item == Item::stone);
  CHECK(session.hotbar() == 0);

  session.select_hotbar(3);
  CHECK(session.hotbar() == 3);
  session.select_hotbar(-1);  // out of range is a no-op
  session.select_hotbar(9);
  CHECK(session.hotbar() == 3);
}

TEST_CASE("session: spawn lands the player on solid ground") {
  Session session;
  session.generate(0xC0FFEEu);
  session.spawn();
  const auto p = session.player().position();
  CHECK(p.x >= 0.0f);
  CHECK(p.x <= static_cast<float>(voxel::kSeedSizeX));
  CHECK(p.z >= 0.0f);
  CHECK(p.z <= static_cast<float>(voxel::kSeedSizeZ));
  // Standing: the cell under the feet is solid, the body cells are not.
  const int bx = static_cast<int>(p.x);
  const int by = static_cast<int>(std::floor(p.y - session.player().tuning_half_height())) - 1;
  const int bz = static_cast<int>(p.z);
  CHECK(voxel::is_solid(session.world().block_at(bx, by, bz)));
  settle(session);
  CHECK(session.player().grounded());
}

TEST_CASE("session: walking moves, a wall stops") {
  Session session;
  session.generate(0xC0FFEEu);
  session.spawn();
  settle(session);
  const auto start = session.player().position();

  // Hold forward for two seconds on open ground: the controller moves.
  for (int i = 0; i < 120; ++i) session.tick(holding(true), kTick);
  const auto walked = session.player().position();
  const float dx = walked.x - start.x;
  const float dz = walked.z - start.z;
  CHECK(std::sqrt(dx * dx + dz * dz) > 1.0f);

  // Build a solid slab wall across the path, ahead of the current
  // position, and keep walking: the player must never enter a wall
  // cell (the swept-AABB controller blocks it).
  const auto look = session.player().look_direction();
  const int wall_x = static_cast<int>(walked.x + look.x * 3.0f);
  const int wall_z = static_cast<int>(walked.z + look.z * 3.0f);
  const int surface = session.world().surface_height(wall_x, wall_z);
  REQUIRE(surface >= 0);
  // The wall's own cell offsets - spelled off_x/off_z so they do not
  // shadow the walk deltas (dx/dz) measured above.
  for (int off_x = -2; off_x <= 2; ++off_x) {
    for (int dy = -1; dy <= 3; ++dy) {
      for (int off_z = -2; off_z <= 2; ++off_z) {
        (void)session.world().set_block(wall_x + off_x, surface + dy,
                                        wall_z + off_z, Block::stone);
      }
    }
  }
  for (int i = 0; i < 240; ++i) session.tick(holding(true), kTick);
  const auto stopped = session.player().position();
  // Never inside a solid cell...
  const int body_x = static_cast<int>(stopped.x);
  const int body_y = static_cast<int>(
      stopped.y - session.player().tuning_half_height());
  const int body_z = static_cast<int>(stopped.z);
  for (int dy = 0; dy <= 2; ++dy) {
    CHECK_FALSE(voxel::is_solid(
        session.world().block_at(body_x, body_y + dy, body_z)));
  }
  // ...and never through the wall: the along-look distance from where
  // the walk started stays short of the wall's near face.
  const float walked_along = (stopped.x - walked.x) * look.x +
                             (stopped.z - walked.z) * look.z;
  CHECK(walked_along < 3.0f);
}

TEST_CASE("session: jumping rises and lands") {
  Session session;
  session.generate(0xC0FFEEu);
  session.spawn();
  settle(session);
  REQUIRE(session.player().grounded());
  const auto ground_y = session.player().position().y;

  float apex = ground_y;
  for (int i = 0; i < 120; ++i) {
    session.tick(holding(false, true), kTick);  // hold jump
    apex = std::max(apex, session.player().position().y);
  }
  CHECK(apex > ground_y + 0.5f);  // ~1.5 m apex per the tuning
  settle(session);
  CHECK(session.player().grounded());
  CHECK(session.player().position().y == doctest::Approx(ground_y)
                                            .epsilon(0.01));
}

TEST_CASE("session: mining a block credits the drop, edits and sounds") {
  Session session;
  session.generate(0xC0FFEEu);
  session.spawn();
  settle(session);
  // Aim straight down at the block under the feet and hold LMB until
  // the dig completes (the starter grass item is not a tool; grass is
  // level-0 harvestable).
  session.tick(aiming_down(), kTick);  // clamp the pitch first
  const auto eye = session.player().eye_position();
  const int below_x = static_cast<int>(eye.x);
  const int below_z = static_cast<int>(eye.z);
  const int below_y = session.world().surface_height(below_x, below_z);
  REQUIRE(below_y >= 0);
  const Block was = session.world().block_at(below_x, below_y, below_z);
  REQUIRE(was != Block::air);

  bool broke = false;
  for (int i = 0; i < 600 && !broke; ++i) {
    session.tick(aiming_down(true), kTick);
    if (session.world().block_at(below_x, below_y, below_z) == Block::air) {
      broke = true;
    }
  }
  REQUIRE(broke);
  // The drop landed in the inventory...
  const auto& def = voxel::block_def(was);
  if (def.drop_count > 0) {
    bool credited = false;
    for (std::size_t i = 0; i < voxel::kInventorySize; ++i) {
      const auto& stack = session.inventory().slot(i);
      if (stack.item == def.drop && stack.count >= def.drop_count) {
        credited = true;
      }
    }
    CHECK(credited);
  }
  // ...the renderer heard which chunks to rebuild...
  const auto edits = session.take_edits();
  REQUIRE_FALSE(edits.empty());
  bool names_the_cell = false;
  for (const auto& edit : edits) {
    if (edit.chunk_x == below_x / voxel::kChunkSizeX &&
        edit.chunk_z == below_z / voxel::kChunkSizeZ) {
      names_the_cell = true;
    }
  }
  CHECK(names_the_cell);
  // ...and the audio bridge got its break one-shot.
  const auto sounds = session.take_sounds();
  REQUIRE_FALSE(sounds.empty());
  CHECK(sounds.front().id == Session::kSoundBreak);
  // The drains are one-shot queues: the second read is empty.
  CHECK(session.take_edits().empty());
  CHECK(session.take_sounds().empty());
}

TEST_CASE("session: placing consumes the item and respects the player") {
  Session session;
  session.generate(0xC0FFEEu);
  session.spawn();
  settle(session);
  session.select_hotbar(1);  // dirt
  const auto before = session.inventory().slot(1).count;

  // Aiming straight down, the place cell would be the player's own
  // feet cell: the entombment rule refuses it (nothing placed).
  session.tick(aiming_down(), kTick);
  voxel::input::Intents place_down = aiming_down();
  place_down.place = true;
  session.tick(place_down, kTick);
  CHECK(session.inventory().slot(1).count == before);

  // Pitch back up (the clamp is persistent controller state): the ray
  // now walks the terrain ahead and settles on a face; the place cell
  // is that face's neighbor - air, and outside the player's box.
  // A deterministic target: a tall wide stone wall three cells ahead,
  // spanning every eye height and the whole view corridor, so the
  // pitch sweep cannot miss it (the bare terrain can be pits, slopes
  // or trees with no clear place cell in reach).
  const auto pos = session.player().position();
  const int wall_x = static_cast<int>(pos.x);
  const int wall_z = static_cast<int>(pos.z) - 3;
  const int wall_base = session.world().surface_height(wall_x, wall_z);
  REQUIRE(wall_base >= 0);
  for (int dx = -3; dx <= 3; ++dx) {
    for (int dy = -4; dy <= 8; ++dy) {
      (void)session.world().set_block(wall_x + dx, wall_base + dy, wall_z,
                                      Block::stone);
    }
  }
  // Pitch up gradually from straight-down, stopping at the first hit
  // whose place cell is air and clear of the player (steep angles hit
  // the ground right underfoot - the entombment rule refuses those).
  voxel::input::Intents aim_ahead;
  aim_ahead.move.look_dy = -150.0f;  // pitch up ~9 degrees per tick
  bool found_clear_spot = false;
  for (int i = 0; i < 12 && !found_clear_spot; ++i) {
    session.tick(aim_ahead, kTick);
    const auto& candidate = session.target();
    if (!candidate.hit) continue;
    const int cx = candidate.cell.x + candidate.normal.x;
    const int cy = candidate.cell.y + candidate.normal.y;
    const int cz = candidate.cell.z + candidate.normal.z;
    if (session.world().block_at(cx, cy, cz) != Block::air) continue;
    const float dx = pos.x - (cx + 0.5f);
    const float dz = pos.z - (cz + 0.5f);
    if (std::sqrt(dx * dx + dz * dz) >= 1.2f) found_clear_spot = true;
  }
  REQUIRE(found_clear_spot);
  voxel::input::Intents place_ahead;
  place_ahead.place = true;
  const auto& hit = session.target();
  const int px = hit.cell.x + hit.normal.x;
  const int py = hit.cell.y + hit.normal.y;
  const int pz = hit.cell.z + hit.normal.z;
  REQUIRE(session.world().block_at(px, py, pz) == Block::air);
  session.tick(place_ahead, kTick);
  CHECK(session.world().block_at(px, py, pz) == Block::dirt);
  CHECK(session.inventory().slot(1).count == before - 1);
  CHECK_FALSE(session.take_sounds().empty());  // the place one-shot
}

TEST_CASE("session: crafting consumes materials and yields the output") {
  Session session;
  // Recipe 0: 1 wood -> 4 planks; the starter supplies carry wood.
  const auto wood_before = session.inventory().slot(3).count;  // wood stack
  REQUIRE(session.inventory().slot(3).item == Item::wood);
  CHECK(session.craft(0));
  // The planks landed somewhere; the wood paid one.
  bool planks_credited = false;
  for (std::size_t i = 0; i < voxel::kInventorySize; ++i) {
    const auto& stack = session.inventory().slot(i);
    if (stack.item == Item::planks) planks_credited = true;
  }
  CHECK(planks_credited);
  CHECK(session.inventory().slot(3).count == wood_before - 1);
  // A bad index refuses cleanly; a missing-material recipe fails.
  CHECK_FALSE(session.craft(voxel::kRecipes.size()));
  // Recipe: 4 sand -> glass; craft it 4 times to exhaust the 16 starter
  // sand, then the 5th must fail.
  for (int i = 0; i < 4; ++i) CHECK(session.craft(4));
  CHECK_FALSE(session.craft(4));
}

TEST_CASE("session: a hotbar switch cancels the in-progress dig") {
  Session session;
  session.generate(0xC0FFEEu);
  session.spawn();
  settle(session);
  session.tick(aiming_down(), kTick);
  for (int i = 0; i < 5; ++i) session.tick(aiming_down(true), kTick);
  CHECK(session.mining().active());
  voxel::input::Intents swap = aiming_down(false);  // LMB lifted
  swap.hotbar_select = 4;
  session.tick(swap, kTick);
  CHECK_FALSE(session.mining().active());
  // While the button stays held instead, the swap restarts the dig
  // clock on the same target (progress back to zero, still active).
  for (int i = 0; i < 10; ++i) session.tick(aiming_down(true), kTick);
  REQUIRE(session.mining().active());
  const float before_retime = session.mining().progress();
  REQUIRE(before_retime > 0.0f);
  voxel::input::Intents retime = aiming_down(true);
  retime.hotbar_select = 5;
  session.tick(retime, kTick);
  CHECK(session.mining().active());
  // The swap restarted the clock: the same tick's dt is all the
  // progress there is - strictly less than the ten-tick dig before.
  CHECK(session.mining().progress() < before_retime);
}

TEST_CASE("mapper: raw key state becomes one frame's intents") {
  voxel::input::Mapper mapper;
  ws::input::InputFrame raw{};
  raw.key_down[voxel::input::kKeyW] = true;
  raw.key_down[voxel::input::kKeyShiftL] = true;
  raw.key_pressed[voxel::input::kKeySpace] = true;
  raw.key_pressed[voxel::input::kKeyE] = true;
  raw.key_pressed['4'] = true;  // hotbar slot 3 (kKey1 + 3 == '4')
  raw.key_pressed[voxel::input::kKeyF1 + 1] = true;  // F2
  raw.mouse_down[0] = true;
  raw.mouse_pressed[1] = true;

  const auto intents = mapper.consume(raw, nullptr);
  CHECK(intents.move.forward);
  CHECK(intents.move.sprint);
  CHECK(intents.move.jump);
  CHECK(intents.toggle_inventory);
  CHECK(intents.hotbar_select == 3);
  CHECK(intents.craft_shortcut == 1);  // F2 -> recipe 1
  CHECK(intents.mine_held);
  CHECK(intents.place);

  // The look accumulator: moves accumulate only while gameplay owns
  // the pointer, and consume() drains it once.
  mapper.mouse_moved(10.0f, 10.0f, true);
  mapper.mouse_moved(25.0f, 14.0f, true);
  CHECK(mapper.look_pending());
  ws::input::InputFrame still{};
  const auto turned = mapper.consume(still, nullptr);
  CHECK(turned.move.look_dx == doctest::Approx(15.0f));
  CHECK(turned.move.look_dy == doctest::Approx(4.0f));
  CHECK_FALSE(mapper.look_pending());
  // A modal (paused) frame accumulates nothing...
  mapper.mouse_moved(1.0f, 1.0f, false);
  mapper.mouse_moved(3.0f, 2.0f, false);
  const auto paused = mapper.consume(still, nullptr);
  CHECK(paused.move.look_dx == 0.0f);
  CHECK(paused.move.look_dy == 0.0f);
  // ...and the modal click is captured for the menus to take.
  CHECK(mapper.mouse_button_pressed(true, true));
  CHECK(mapper.take_click());
  CHECK_FALSE(mapper.take_click());
  CHECK_FALSE(mapper.mouse_button_pressed(false, true));
  CHECK_FALSE(mapper.mouse_button_pressed(true, false));
}

TEST_CASE("mapper: crafting shortcuts reserve F3 for diagnostics") {
  using voxel::input::craft_function_key_for_recipe;
  using voxel::input::craft_recipe_for_function_key;
  using voxel::input::kKeyF1;
  CHECK(craft_recipe_for_function_key(kKeyF1) == 0);
  CHECK(craft_recipe_for_function_key(kKeyF1 + 1) == 1);
  CHECK(craft_recipe_for_function_key(kKeyF1 + 2) == -1);
  CHECK(craft_recipe_for_function_key(kKeyF1 + 3) == 2);
  CHECK(craft_recipe_for_function_key(kKeyF1 + 11) == 10);
  CHECK(craft_recipe_for_function_key(kKeyF1 + 12) == -1);
  for (std::size_t recipe = 0; recipe < 11; ++recipe) {
    CHECK(craft_recipe_for_function_key(
              kKeyF1 + craft_function_key_for_recipe(recipe) - 1) ==
          static_cast<int>(recipe));
  }
  CHECK(craft_function_key_for_recipe(2) == 4);
  CHECK(craft_function_key_for_recipe(10) == 12);
  CHECK(craft_function_key_for_recipe(11) == 0);
}

TEST_CASE("menus: language and slider hit areas stay distinct") {
  constexpr float fw = 1280.0f, fh = 720.0f;
  const auto language = voxel::settings_menu::language_control(fw, fh);
  const auto cycle = voxel::menu_ui::settings_click(
      fw, fh, language.x + language.w * 0.5f,
      language.y + language.h * 0.5f);
  CHECK(cycle.cycle_language);
  CHECK(cycle.index == -1);
  const auto outside = voxel::menu_ui::settings_click(fw, fh, 2.0f, 2.0f);
  CHECK_FALSE(outside.cycle_language);
  CHECK(outside.index == -1);
  const auto sliders = voxel::settings_menu::layout(fw, fh);
  const auto& last = sliders.back().bounds;
  CHECK(language.y >= last.y + last.h + 12.0f);
  const auto slider = voxel::menu_ui::settings_click(
      fw, fh, last.x + last.w * 0.5f, last.y + last.h * 0.5f);
  CHECK(slider.index == 2);
  CHECK_FALSE(slider.cycle_language);
}

TEST_CASE("mapper: the scripted benchmark overrides movement only") {
  voxel::input::Mapper mapper;
  ws::input::InputFrame raw{};
  raw.key_down[voxel::input::kKeyW] = true;
  raw.mouse_down[0] = true;
  raw.mouse_pressed[1] = true;
  voxel::Player::MoveInput scripted{};
  scripted.look_dx = 0.1745f;  // the bench's scripted turn

  const auto intents = mapper.consume(raw, &scripted);
  CHECK_FALSE(intents.move.forward);  // the scripted input won
  CHECK(intents.move.look_dx == doctest::Approx(0.1745f));
  CHECK_FALSE(intents.mine_held);  // a scripted frame never mines/places
  CHECK_FALSE(intents.place);
}

namespace {

using UiRect = voxel::menu_ui::UiRect;

struct Pt {
  float x;
  float y;
};

[[nodiscard]] Pt center_of(const UiRect& r) {
  return {r.x + r.w * 0.5f, r.y + r.h * 0.5f};
}

[[nodiscard]] bool rect_inside(const UiRect& outer, const UiRect& inner) {
  return inner.x >= outer.x && inner.y >= outer.y &&
         inner.x + inner.w <= outer.x + outer.w &&
         inner.y + inner.h <= outer.y + outer.h;
}

[[nodiscard]] bool rects_overlap(const UiRect& a, const UiRect& b) {
  return a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h &&
         b.y < a.y + a.h;
}

}  // namespace

TEST_CASE("menus: the panels' clicks resolve engine-free") {
  using Kind = voxel::menu_ui::InventoryAction::Kind;
  using Panel = voxel::menu_ui::InventoryPanel;
  constexpr float fw = 1280.0f, fh = 720.0f;

  // Visual order is storage (two rows) above the hotbar; the backing slot
  // numbers are unchanged: hotbar 0..8, storage 9..26.
  CHECK(Panel::backing_index(0) == 9);
  CHECK(Panel::backing_index(9) == 18);
  CHECK(Panel::backing_index(18) == 0);
  CHECK(Panel::backing_index(26) == 8);

  // Every slot resolves to itself at its centre - the same rect the panel
  // paints - and the whole grid sits inside the panel without overlaps.
  const UiRect panel = Panel::panel(fw, fh);
  for (int visual = 0; visual < 27; ++visual) {
    const UiRect slot = Panel::slot_rect(fw, fh, visual);
    CHECK(rect_inside(panel, slot));
    const Pt c = center_of(slot);
    const auto click = voxel::menu_ui::inventory_click(true, fw, fh, c.x, c.y);
    const int backing = Panel::backing_index(visual);
    CHECK(click.kind ==
          (backing < 9 ? Kind::SelectHotbar : Kind::SwapSlot));
    CHECK(click.index == backing);
    for (int other = visual + 1; other < 27; ++other) {
      CHECK_FALSE(rects_overlap(slot, Panel::slot_rect(fw, fh, other)));
    }
  }
  // The gap between two slots is dead space, and so is the screen corner.
  const UiRect first = Panel::slot_rect(fw, fh, 0);
  auto click = voxel::menu_ui::inventory_click(
      true, fw, fh, first.x + first.w + 3.0f, first.y + 10.0f);
  CHECK(click.kind == Kind::None);
  click = voxel::menu_ui::inventory_click(true, fw, fh, 5.0f, 5.0f);
  CHECK(click.kind == Kind::None);
  // The inspector card is inside the panel and clear of the slot grid.
  const UiRect inspector = Panel::inspector(fw, fh);
  CHECK(rect_inside(panel, inspector));
  for (int visual = 0; visual < 27; ++visual) {
    CHECK_FALSE(rects_overlap(inspector, Panel::slot_rect(fw, fh, visual)));
  }

  // Crafting view: every recipe row crafts its own recipe, inside the panel.
  const float cx0 = (fw - voxel::menu_ui::CraftPanel::kWidth) * 0.5f;
  const float cy0 = (fh - voxel::menu_ui::CraftPanel::kHeight) * 0.5f;
  const UiRect craft_panel{cx0, cy0, voxel::menu_ui::CraftPanel::kWidth,
                           voxel::menu_ui::CraftPanel::kHeight};
  for (std::size_t i = 0; i < voxel::kRecipes.size(); ++i) {
    const UiRect row{cx0 + voxel::menu_ui::CraftPanel::row_x(i),
                     cy0 + voxel::menu_ui::CraftPanel::row_y(i),
                     voxel::menu_ui::CraftPanel::kRowW,
                     voxel::menu_ui::CraftPanel::kRowH};
    CHECK(rect_inside(craft_panel, row));
    const Pt c = center_of(row);
    click = voxel::menu_ui::inventory_click(false, fw, fh, c.x, c.y);
    CHECK(click.kind == Kind::Craft);
    CHECK(click.index == static_cast<int>(i));
  }
}

TEST_CASE("menus: the entry screen's clicks resolve engine-free") {
  using Kind = voxel::menu_ui::EntryAction::Kind;
  using Model = voxel::menu_ui::EntryModel;
  constexpr float fw = 1280.0f, fh = 720.0f;
  const voxel::menu_ui::EntryLayout L = voxel::menu_ui::entry_layout(fw, fh);
  const auto click_at = [&](const Model& model, const UiRect& r) {
    const Pt c = center_of(r);
    return voxel::menu_ui::entry_click(model, fw, fh, c.x, c.y);
  };

  // A stable selected world, not a PNG, enables Play.
  Model ready{false, true, false, true, 42u, nullptr};
  ready.worlds = {{7, "Watershed", 42, 1000}};
  ready.selected_world = 7;
  auto action = click_at(ready, L.buttons[2]);
  CHECK(action.kind == Kind::Play);
  Model no_preview = ready;
  no_preview.preview_loaded = false;
  action = click_at(no_preview, L.buttons[2]);
  CHECK(action.kind == Kind::Play);
  Model unselected = no_preview;
  unselected.selected_world = 0;
  action = click_at(unselected, L.buttons[2]);
  CHECK(action.kind == Kind::None);

  // World rows carry the manifest's stable ID; world management never depends
  // on the display name or the optional preview.
  action = click_at(no_preview, L.world_rows[0]);
  CHECK(action.kind == Kind::SelectWorld);
  CHECK(action.id == 7);
  action = click_at(no_preview, L.world_actions[0]);
  CHECK(action.kind == Kind::CreateWorld);
  action = click_at(no_preview, L.world_actions[1]);
  CHECK(action.kind == Kind::ImportLegacy);
  action = click_at(no_preview, L.world_actions[2]);
  CHECK(action.kind == Kind::RenameWorld);
  action = click_at(no_preview, L.world_actions[3]);
  CHECK(action.kind == Kind::DeleteWorld);
  action = click_at(unselected, L.world_actions[2]);
  CHECK(action.kind == Kind::None);
  action = click_at(unselected, L.world_actions[3]);
  CHECK(action.kind == Kind::None);

  for (int i = 1; i < 6; ++i) {
    no_preview.worlds.push_back(
        {static_cast<std::uint64_t>(7 + i), "Another",
         42u + static_cast<std::uint32_t>(i), 1000});
  }
  action = click_at(no_preview, L.page_next);
  CHECK(action.kind == Kind::WorldNext);
  no_preview.world_page = 1;
  action = click_at(no_preview, L.page_previous);
  CHECK(action.kind == Kind::WorldPrevious);
  action = click_at(no_preview, L.world_rows[0]);
  CHECK(action.kind == Kind::SelectWorld);
  CHECK(action.id == 12);

  // The preview is an overlay: it never turns its old world-list area into
  // management actions, and WORLD LIST returns to the catalog.
  action = click_at(ready, L.close_preview);
  CHECK(action.kind == Kind::ClosePreview);
  action = click_at(ready, L.tab_raw);
  CHECK(action.kind == Kind::TabRaw);
  action = click_at(ready, L.tab_rgb);
  CHECK(action.kind == Kind::TabRgb);
  action = click_at(ready, L.world_actions[0]);
  CHECK(action.kind == Kind::None);

  // GENERATE and the seed controls.
  action = click_at(ready, L.buttons[0]);
  CHECK(action.kind == Kind::Generate);
  action = click_at(ready, L.seed_controls[0]);
  CHECK(action.kind == Kind::SeedDec);
  action = click_at(ready, L.seed_controls[1]);
  CHECK(action.kind == Kind::SeedInc);
  action = click_at(ready, L.seed_controls[2]);
  CHECK(action.kind == Kind::SeedRandom);

  Model busy = ready;
  busy.generating = true;
  action = click_at(busy, L.buttons[2]);
  CHECK(action.kind == Kind::None);
  action = click_at(busy, L.seed_controls[0]);
  CHECK(action.kind == Kind::None);
  Model catalog_busy = no_preview;
  catalog_busy.catalog_busy = true;
  for (const UiRect* rect :
       {&L.buttons[2], &L.world_rows[0], &L.world_actions[0]}) {
    action = click_at(catalog_busy, *rect);
    CHECK(action.kind == Kind::None);
  }
}

TEST_CASE("menus: the entry layout is coherent at common window sizes") {
  const float sizes[][2] = {
      {1280.0f, 720.0f}, {1366.0f, 768.0f}, {1600.0f, 900.0f},
      {1920.0f, 1080.0f}, {2560.0f, 1440.0f}};
  for (const auto& size : sizes) {
    const auto L = voxel::menu_ui::entry_layout(size[0], size[1]);
    // The panel is centred and on screen.
    CHECK(L.panel.x >= 0.0f);
    CHECK(L.panel.y >= 0.0f);
    CHECK(L.panel.x + L.panel.w <= size[0]);
    CHECK(L.panel.y + L.panel.h <= size[1]);
    // The logo band sits above the panel without touching it.
    if (L.logo_cell > 0.0f) {
      CHECK(L.logo.y + L.logo.h <= L.panel.y + 0.01f);
    }
    // Everything interactive is inside the panel.
    std::vector<UiRect> rects;
    for (const UiRect& r : L.world_rows) rects.push_back(r);
    for (const UiRect& r : L.world_actions) rects.push_back(r);
    for (const UiRect& r : L.seed_controls) rects.push_back(r);
    for (const UiRect& r : L.buttons) rects.push_back(r);
    rects.push_back(L.page_previous);
    rects.push_back(L.page_next);
    rects.push_back(L.name_field);
    rects.push_back(L.seed_field);
    rects.push_back(L.legend);
    rects.push_back(L.status);
    rects.push_back(L.tab_raw);
    rects.push_back(L.tab_rgb);
    rects.push_back(L.close_preview);
    rects.push_back(L.preview);
    for (const UiRect& r : rects) CHECK(rect_inside(L.panel, r));
    // No two controls share a pixel, so a click can never be ambiguous.
    // (Tabs and the preview replace the world list, so they are exempt
    // from the list's own controls.)
    std::vector<UiRect> live;
    for (const UiRect& r : L.world_rows) live.push_back(r);
    for (const UiRect& r : L.world_actions) live.push_back(r);
    for (const UiRect& r : L.seed_controls) live.push_back(r);
    for (const UiRect& r : L.buttons) live.push_back(r);
    live.push_back(L.page_previous);
    live.push_back(L.page_next);
    live.push_back(L.name_field);
    live.push_back(L.status);
    for (std::size_t i = 0; i < live.size(); ++i) {
      for (std::size_t j = i + 1; j < live.size(); ++j) {
        CHECK_FALSE(rects_overlap(live[i], live[j]));
      }
    }
    // The two columns never meet.
    CHECK(L.left_x + L.left_w < L.right_x);
  }
}

TEST_CASE("menus: the settings sliders sit on cards inside the panel") {
  const float sizes[][2] = {{1280.0f, 720.0f}, {1920.0f, 1080.0f}};
  for (const auto& size : sizes) {
    const float px = (size[0] - voxel::settings_menu::kPanelWidth) * 0.5f;
    const float py = (size[1] - voxel::settings_menu::kPanelHeight) * 0.5f;
    const auto sliders = voxel::settings_menu::layout(size[0], size[1]);
    for (const auto& slider : sliders) {
      // The card spans slider.y - 44 .. slider.y + 22 and px + 24 .. -24.
      CHECK(slider.bounds.x >= px + 24.0f);
      CHECK(slider.bounds.x + slider.bounds.w <=
            px + voxel::settings_menu::kPanelWidth - 24.0f);
      CHECK(slider.bounds.y - 44.0f >= py + 50.0f);
      CHECK(slider.bounds.y + 22.0f <=
            py + voxel::settings_menu::kPanelHeight - 40.0f);
    }
    // Cards never touch: the step is larger than a card.
    CHECK(voxel::settings_menu::kSliderStep > 66.0f);
  }
}

TEST_CASE("hud: items have player-facing display names") {
  CHECK(std::string(voxel::hud::display_name(Item::cobblestone)) ==
        "cobblestone");
  CHECK(std::string(voxel::hud::display_name(Item::iron_ingot)) ==
        "iron ingot");
  CHECK(std::string(voxel::hud::display_name(Item::iron_ore)) == "iron ore");
  CHECK(std::string(voxel::hud::display_name(Item::stone_pickaxe)) ==
        "stone pickaxe");
  CHECK(std::string(voxel::hud::display_name(Item::grass)) == "grass");
}

TEST_CASE("session: state machine + session wiring is replay-safe") {
  // The same scripted frame sequence produces the same world - the
  // headless equivalent of the deterministic player replay.
  auto run_script = [](Session& session) {
    session.generate(0xC070u);
    session.spawn();
    for (int i = 0; i < 60; ++i) session.tick(holding(true), kTick);
    session.tick(aiming_down(), kTick);
    for (int i = 0; i < 30; ++i) session.tick(aiming_down(true), kTick);
  };
  Session a;
  Session b;
  run_script(a);
  run_script(b);
  for (int x = 0; x < voxel::kSeedSizeX; x += 7) {
    for (int z = 0; z < voxel::kSeedSizeZ; z += 7) {
      for (int y = 0; y < voxel::kChunkSizeY; y += 5) {
        CHECK(a.world().block_at(x, y, z) == b.world().block_at(x, y, z));
      }
    }
  }
  CHECK(a.player().position().x == doctest::Approx(
                                       b.player().position().x)
                                       .epsilon(0.0001));
}

TEST_CASE("accessibility: UI scale has one camera and pointer transform") {
  const auto view = voxel::accessibility::ui_view(1600.0f, 900.0f, 2.0f);
  CHECK(view.scale == 2.0f);
  CHECK(view.width == 800.0f);
  CHECK(view.height == 450.0f);
  CHECK(view.pointer_x(640.0f) == 320.0f);
  CHECK(view.pointer_y(450.0f) == 225.0f);
  const auto camera = view.camera();
  CHECK(camera.x == 400.0f);
  CHECK(camera.y == 225.0f);
  CHECK(camera.zoom == 2.0f);

  CHECK(voxel::accessibility::sanitize_ui_scale(0.0f) == 0.75f);
  CHECK(voxel::accessibility::sanitize_ui_scale(20.0f) == 2.0f);
  CHECK(voxel::accessibility::sanitize_ui_scale(
            std::numeric_limits<float>::quiet_NaN()) == 1.0f);
  CHECK(voxel::accessibility::sanitize_ui_scale(
            std::numeric_limits<float>::infinity()) == 1.0f);
}

TEST_CASE("accessibility: reduced motion preserves mining semantics") {
  using voxel::accessibility::presented_crack_stage;
  CHECK(presented_crack_stage(7, true) == 0);
  CHECK(presented_crack_stage(7, false) == 7);
  CHECK(presented_crack_stage(-1, true) == -1);
  CHECK(presented_crack_stage(0, true) == 0);
}

TEST_CASE("accessibility: compact settings keep rows clear of chrome") {
  namespace menu = voxel::settings_menu;
  for (const float height : {720.0f, 450.0f, 360.0f, 300.0f, 200.0f}) {
    const auto panel = menu::panel(800.0f, height);
    const int visible = menu::visible_count(height);
    REQUIRE(visible >= 1);
    for (int slot = 0; slot < visible; ++slot) {
      const auto row = menu::control_bounds(800.0f, height, 9, 9 - slot);
      CHECK(row.y + row.h <= panel.y + panel.h - 28.0f);
      CHECK(row.x >= panel.x);
      CHECK(row.x + row.w <= panel.x + panel.w);
    }
    const auto slider = menu::control_bounds(800.0f, height, 0, 0);
    CHECK(slider.y - 44.0f >= panel.y + 50.0f);
  }

  menu::Navigation navigation{};
  menu::move_focus(navigation, 4, 360.0f);
  CHECK(navigation.focus == 4);
  CHECK(menu::control_visible(360.0f, navigation.focus, navigation.scroll));
  menu::move_focus(navigation, -5, 360.0f);
  CHECK(navigation.focus == 9);
  CHECK(menu::control_visible(360.0f, navigation.focus, navigation.scroll));
  menu::move_focus(navigation, 1, 360.0f);
  CHECK(navigation.focus == 0);
  CHECK(navigation.scroll == 0);
}

TEST_CASE("accessibility: every settings control has bounded keyboard behavior") {
  namespace menu = voxel::settings_menu;
  voxel::Settings settings;
  for (int i = 0; i < 100; ++i) {
    menu::adjust(settings, menu::mouse_sensitivity, 1);
    menu::adjust(settings, menu::field_of_view, 1);
    menu::adjust(settings, menu::render_distance, 1);
    menu::adjust(settings, menu::ui_scale, 1);
  }
  CHECK(settings.mouse_sensitivity == doctest::Approx(0.0060f));
  CHECK(settings.fov_degrees == 110.0f);
  CHECK(settings.render_distance == 256.0f);
  CHECK(settings.ui_scale == 2.0f);
  for (int i = 0; i < 100; ++i) {
    menu::adjust(settings, menu::mouse_sensitivity, -1);
    menu::adjust(settings, menu::field_of_view, -1);
    menu::adjust(settings, menu::render_distance, -1);
    menu::adjust(settings, menu::ui_scale, -1);
  }
  CHECK(settings.mouse_sensitivity == doctest::Approx(0.0005f));
  CHECK(settings.fov_degrees == 60.0f);
  CHECK(settings.render_distance == 32.0f);
  CHECK(settings.ui_scale == 0.75f);

  menu::adjust(settings, menu::language, 1);
  CHECK(settings.language == voxel::Language::portuguese_brazil);
  menu::adjust(settings, menu::language, -1);
  CHECK(settings.language == voxel::Language::english);
  menu::adjust(settings, menu::color_palette, 1);
  CHECK(settings.color_palette == voxel::ColorPalette::colorblind_safe);
  menu::adjust(settings, menu::captions, 1);
  menu::adjust(settings, menu::reduced_motion, 1);
  menu::adjust(settings, menu::toggle_mining, 1);
  menu::adjust(settings, menu::toggle_sprint, 1);
  CHECK(settings.captions);
  CHECK(settings.reduced_motion);
  CHECK(settings.toggle_mining);
  CHECK(settings.toggle_sprint);
}

TEST_CASE("accessibility: settings clicks activate and scroll the visible window") {
  namespace menu = voxel::settings_menu;
  constexpr float width = 1280.0f, height = 720.0f;
  const auto up = menu::scroll_up_control(width, height);
  const auto down = menu::scroll_down_control(width, height);
  auto click = voxel::menu_ui::settings_click(
      width, height, up.x + 1.0f, up.y + 1.0f, 2);
  CHECK(click.scroll_delta == -1);
  click = voxel::menu_ui::settings_click(
      width, height, down.x + 1.0f, down.y + 1.0f, 2);
  CHECK(click.scroll_delta == 1);

  const auto captions = menu::control_bounds(width, height, menu::captions, 6);
  click = voxel::menu_ui::settings_click(
      width, height, captions.x + 4.0f, captions.y + 4.0f, 6);
  CHECK(click.control == menu::captions);
  CHECK(click.activate);
  CHECK_FALSE(click.cycle_language);
  const auto hidden = menu::control_bounds(width, height, menu::language, 0);
  click = voxel::menu_ui::settings_click(
      width, height, hidden.x + 4.0f, hidden.y + 4.0f, 6);
  // The old row's screen position now belongs to the visible scrolled row.
  CHECK(click.control == menu::toggle_sprint);
}

TEST_CASE("mapper: toggle actions use edges and reset across modal boundaries") {
  voxel::input::Mapper mapper;
  voxel::Settings settings;
  settings.toggle_mining = true;
  settings.toggle_sprint = true;
  ws::input::InputFrame raw{};
  raw.mouse_pressed[0] = true;
  raw.key_pressed[voxel::input::kKeyShiftL] = true;
  auto intents = mapper.consume(raw, nullptr, settings, true);
  CHECK(intents.mine_held);
  CHECK(intents.move.sprint);

  raw = {};
  raw.mouse_down[0] = true;
  raw.key_down[voxel::input::kKeyShiftL] = true;
  intents = mapper.consume(raw, nullptr, settings, true);
  CHECK(intents.mine_held);
  CHECK(intents.move.sprint);
  raw.mouse_pressed[0] = true;
  raw.key_pressed[voxel::input::kKeyShiftL] = true;
  intents = mapper.consume(raw, nullptr, settings, true);
  CHECK_FALSE(intents.mine_held);
  CHECK_FALSE(intents.move.sprint);

  raw = {};
  raw.mouse_pressed[0] = true;
  raw.key_pressed[voxel::input::kKeyShiftL] = true;
  CHECK(mapper.consume(raw, nullptr, settings, true).mine_held);
  intents = mapper.consume({}, nullptr, settings, false);
  CHECK_FALSE(intents.mine_held);
  CHECK_FALSE(intents.move.sprint);
  CHECK(intents.move.look_dx == 0.0f);
  CHECK(intents.move.look_dy == 0.0f);
  raw = {};
  raw.mouse_down[0] = true;
  raw.key_down[voxel::input::kKeyShiftL] = true;
  intents = mapper.consume(raw, nullptr, settings, true);
  CHECK_FALSE(intents.mine_held);
  CHECK_FALSE(intents.move.sprint);

  raw.mouse_pressed[0] = true;
  raw.key_pressed[voxel::input::kKeyShiftL] = true;
  CHECK(mapper.consume(raw, nullptr, settings, true).mine_held);
  settings.toggle_mining = false;
  settings.toggle_sprint = false;
  raw = {};
  intents = mapper.consume(raw, nullptr, settings, true);
  CHECK_FALSE(intents.mine_held);
  CHECK_FALSE(intents.move.sprint);
}

TEST_CASE("mapper: scripted movement cannot activate toggle edits") {
  voxel::input::Mapper mapper;
  voxel::Settings settings;
  settings.toggle_mining = true;
  settings.toggle_sprint = true;
  voxel::Player::MoveInput scripted{};
  ws::input::InputFrame raw{};
  raw.mouse_pressed[0] = true;
  raw.mouse_down[0] = true;
  raw.key_pressed[voxel::input::kKeyShiftL] = true;
  const auto intents = mapper.consume(raw, &scripted, settings, true);
  CHECK_FALSE(intents.mine_held);
  CHECK_FALSE(intents.move.sprint);
  CHECK_FALSE(intents.place);
}

TEST_CASE("mapper: keyboard menu intents are explicit") {
  voxel::input::Mapper mapper;
  ws::input::InputFrame raw{};
  raw.key_pressed[voxel::input::kKeyTab] = true;
  raw.key_pressed[voxel::input::kKeyRight] = true;
  raw.key_pressed[voxel::input::kKeyEnter] = true;
  auto intents = mapper.consume(raw, nullptr, {}, false);
  CHECK(intents.menu_focus_delta == 1);
  CHECK(intents.menu_adjust == 1);
  CHECK(intents.menu_activate);
  raw = {};
  raw.key_pressed[voxel::input::kKeyUp] = true;
  raw.key_pressed[voxel::input::kKeyLeft] = true;
  intents = mapper.consume(raw, nullptr, {}, false);
  CHECK(intents.menu_focus_delta == -1);
  CHECK(intents.menu_adjust == -1);
}

TEST_CASE("captions: positional semantics, coalescing and expiry") {
  using voxel::captions::Direction;
  voxel::captions::Queue queue;
  const ws::math::Vec3 listener{};
  const ws::math::Vec3 forward{0.0f, 0.0f, -1.0f};
  const voxel::session::SoundEvent ahead{Session::kSoundBreak, 1.0f,
                                         0.0f, 0.0f, -5.0f};
  queue.push(ahead, listener, forward);
  CHECK(queue.size() == 0);
  queue.set_enabled(true);
  queue.push(ahead, listener, forward);
  REQUIRE(queue.size() == 1);
  CHECK(queue[0].direction == Direction::ahead);
  CHECK(queue[0].distance == doctest::Approx(5.0f));
  queue.push({Session::kSoundBreak, 1.0f, 0.5f, 0.0f, -5.0f},
             listener, forward);
  CHECK(queue.size() == 1);
  CHECK(queue[0].remaining_seconds == queue.kLifetimeSeconds);
  queue.tick(3.0f);
  CHECK(queue[0].remaining_seconds == doctest::Approx(1.0f));
  queue.tick(1.0f);
  CHECK(queue.size() == 0);

  const struct {
    float x, z;
    Direction direction;
    voxel::strings::Id format;
  } directions[] = {
      {0.0f, 5.0f, Direction::behind,
       voxel::strings::Id::caption_place_behind_format},
      {-5.0f, 0.0f, Direction::left,
       voxel::strings::Id::caption_place_left_format},
      {5.0f, 0.0f, Direction::right,
       voxel::strings::Id::caption_place_right_format},
  };
  for (const auto& item : directions) {
    queue.clear();
    queue.push({Session::kSoundPlace, 1.0f, item.x, 0.0f, item.z},
               listener, forward);
    REQUIRE(queue.size() == 1);
    CHECK(queue[0].direction == item.direction);
    CHECK(voxel::captions::format_id(queue[0]) == item.format);
  }
  queue.push({999, 1.0f, 0.0f, 0.0f, -2.0f}, listener, forward);
  CHECK(queue.size() == 1);
  queue.set_enabled(false);
  CHECK(queue.size() == 0);
}

TEST_CASE("captions: a full queue drops only the oldest row") {
  voxel::captions::Queue queue;
  queue.set_enabled(true);
  const ws::math::Vec3 listener{};
  const ws::math::Vec3 forward{0.0f, 0.0f, -1.0f};
  queue.push({Session::kSoundBreak, 1.0f, 0.0f, 0.0f, -4.0f},
             listener, forward);
  queue.push({Session::kSoundPlace, 1.0f, 4.0f, 0.0f, 0.0f},
             listener, forward);
  queue.push({Session::kSoundBreak, 1.0f, 0.0f, 0.0f, 4.0f},
             listener, forward);
  queue.push({Session::kSoundBreak, 1.0f, -4.0f, 0.0f, 0.0f},
             listener, forward);
  REQUIRE(queue.size() == queue.kCapacity);
  CHECK(queue[0].sound_id == Session::kSoundPlace);
  CHECK(queue[0].direction == voxel::captions::Direction::right);
  CHECK(queue[1].direction == voxel::captions::Direction::behind);
  CHECK(queue[2].direction == voxel::captions::Direction::left);
}

TEST_CASE("accessibility: safe UI roles retain dark-panel contrast") {
  namespace theme = voxel::ui_theme;
  const auto previous = theme::active_palette;
  theme::apply_palette(voxel::ColorPalette::colorblind_safe);
  const auto palette = theme::palette_for(voxel::ColorPalette::colorblind_safe);
  CHECK(theme::contrast_ratio(theme::kText, theme::kSlate900) >= 4.5);
  CHECK(theme::contrast_ratio(palette.text_dim, theme::kSlate900) >= 4.5);
  CHECK(theme::contrast_ratio(palette.text_muted, theme::kSlate900) >= 4.5);
  CHECK(theme::contrast_ratio(palette.gold, theme::kSlate900) >= 4.5);
  CHECK(theme::contrast_ratio(palette.moss_light, theme::kSlate900) >= 4.5);
  CHECK(theme::contrast_ratio(palette.target_outline, theme::kSlate900) >= 4.5);
  CHECK(theme::contrast_ratio(palette.crack_overlay, theme::kSlate900) >= 4.5);
  CHECK(theme::kGold == palette.gold);
  CHECK(theme::kMoss == palette.moss);
  CHECK(theme::relative_luminance(palette.target_outline) !=
        theme::relative_luminance(palette.crack_overlay));
  theme::apply_palette(previous);
}

TEST_CASE("hud: block items draw as isometric cubes from the mesher's tiles") {
  namespace atlas = voxel::atlas;
  int top = -1;
  int side = -1;

  REQUIRE(voxel::hud::block_icon_tiles(Item::grass, top, side));
  CHECK(top == atlas::kTileFor[static_cast<int>(Block::grass)][0]);
  CHECK(side == atlas::kTileFor[static_cast<int>(Block::grass)][2]);
  CHECK(top != side);  // green top, dirt-edged side

  REQUIRE(voxel::hud::block_icon_tiles(Item::wood, top, side));
  CHECK(top != side);  // log rings vs bark

  // Iron ore is not placeable but still has a block look.
  REQUIRE(voxel::hud::block_icon_tiles(Item::iron_ore, top, side));
  CHECK(top == atlas::kTileFor[static_cast<int>(Block::iron_ore)][0]);

  // Crafted materials and tools keep their hand-built pixel art.
  CHECK_FALSE(voxel::hud::block_icon_tiles(Item::sticks, top, side));
  CHECK_FALSE(voxel::hud::block_icon_tiles(Item::coal, top, side));
  CHECK_FALSE(voxel::hud::block_icon_tiles(Item::iron_ingot, top, side));
  CHECK_FALSE(voxel::hud::block_icon_tiles(Item::stone_pickaxe, top, side));

  // Whatever answers true must name real atlas tiles.
  for (std::size_t i = 0; i < voxel::kItemCount; ++i) {
    if (voxel::hud::block_icon_tiles(static_cast<Item>(i), top, side)) {
      CHECK(top >= 0);
      CHECK(top < atlas::kTileCount);
      CHECK(side >= 0);
      CHECK(side < atlas::kTileCount);
    }
  }
}

TEST_CASE("ui_theme: fade scales alpha only and clamps") {
  namespace theme = voxel::ui_theme;
  const theme::Color c = theme::rgb(200, 100, 50, 200);
  const theme::Color half = theme::fade(c, 0.5f);
  CHECK(theme::red(half) == 200);
  CHECK(theme::green(half) == 100);
  CHECK(theme::blue(half) == 50);
  CHECK(theme::alpha(half) == 100);
  CHECK(theme::alpha(theme::fade(c, -1.0f)) == 0);
  CHECK(theme::alpha(theme::fade(c, 4.0f)) == 200);
}

TEST_CASE("ui_theme: reduced motion freezes decorative animation") {
  namespace theme = voxel::ui_theme;
  const bool previous = theme::reduced_motion_enabled;
  theme::apply_reduced_motion(false);
  const double a = theme::animation_seconds();
  const double b = theme::animation_seconds();
  CHECK(a >= 0.0);
  CHECK(b >= a);
  for (const float hz : {0.2f, 1.0f, 2.0f, 17.0f}) {
    const float p = theme::pulse(hz);
    CHECK(p >= 0.0f);
    CHECK(p <= 1.0f);
  }
  CHECK(theme::pulse_at(0.0, 1.0f) == doctest::Approx(0.0f));
  CHECK(theme::pulse_at(0.5, 1.0f) == doctest::Approx(1.0f));
  theme::apply_reduced_motion(true);
  CHECK(theme::animation_seconds() == 0.0);
  CHECK(theme::pulse(2.0f) == 0.0f);
  theme::apply_reduced_motion(previous);
}

TEST_CASE("ui_theme: isometric cube geometry is symmetric and inside its box") {
  namespace theme = voxel::ui_theme;
  const float x = 10.0f;
  const float y = 20.0f;
  const float size = 48.0f;
  const theme::IsoCube cube = theme::iso_cube_geometry(x, y, size);
  const float* faces[3] = {&cube.top[0][0], &cube.left[0][0],
                           &cube.right[0][0]};
  for (const float* face : faces) {
    for (int corner = 0; corner < 4; ++corner) {
      CHECK(face[corner * 2] >= x);
      CHECK(face[corner * 2] <= x + size);
      CHECK(face[corner * 2 + 1] >= y);
      CHECK(face[corner * 2 + 1] <= y + size);
    }
  }
  // The three faces meet at one centre vertex on the vertical axis.
  const float cx = x + size * 0.5f;
  CHECK(cube.top[2][0] == doctest::Approx(cx));
  CHECK(cube.left[1][0] == doctest::Approx(cx));
  CHECK(cube.right[0][0] == doctest::Approx(cx));
  CHECK(cube.top[2][1] == doctest::Approx(cube.left[1][1]));
  CHECK(cube.top[2][1] == doctest::Approx(cube.right[0][1]));
  // The apex and the bottom vertex sit on the same axis.
  CHECK(cube.top[0][0] == doctest::Approx(cx));
  CHECK(cube.left[2][0] == doctest::Approx(cx));
  CHECK(cube.top[0][1] < cube.top[2][1]);
  CHECK(cube.left[2][1] > cube.top[2][1]);
  // Left/right silhouettes mirror each other around the axis.
  CHECK(cx - cube.left[0][0] == doctest::Approx(cube.right[1][0] - cx));
  CHECK(cx - cube.left[3][0] == doctest::Approx(cube.right[2][0] - cx));
}
