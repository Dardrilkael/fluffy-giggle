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

#include "gameplay_session.hpp"
#include "input_mapper.hpp"
#include "menus.hpp"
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

TEST_CASE("menus: the panels' clicks resolve engine-free") {
  using Kind = voxel::menu_ui::InventoryAction::Kind;
  constexpr float fw = 1280.0f, fh = 720.0f;
  const float gx = fw * 0.5f - 350.0f + 28.0f;
  const float gy = (fh - 370.0f) * 0.5f + 100.0f;

  // Inventory view: storage occupies the first two rows; the hotbar is
  // the bottom row, as in familiar survival-game inventories.
  auto click = voxel::menu_ui::inventory_click(true, fw, fh, gx + 10.0f,
                                               gy + 10.0f);
  CHECK(click.kind == Kind::SwapSlot);
  CHECK(click.index == 9);
  click = voxel::menu_ui::inventory_click(true, fw, fh, gx + 10.0f,
                                           gy + 56.0f + 10.0f);
  CHECK(click.kind == Kind::SwapSlot);
  CHECK(click.index == 18);
  click = voxel::menu_ui::inventory_click(true, fw, fh, gx + 10.0f,
                                           gy + 112.0f + 16.0f + 10.0f);
  CHECK(click.kind == Kind::SelectHotbar);
  CHECK(click.index == 0);
  click = voxel::menu_ui::inventory_click(true, fw, fh, 5.0f, 5.0f);
  CHECK(click.kind == Kind::None);

  // Crafting view: a recipe row crafts.
  const float rx = (fw - voxel::menu_ui::CraftPanel::kWidth) * 0.5f +
                   voxel::menu_ui::CraftPanel::row_x(0);
  const float ry = (fh - voxel::menu_ui::CraftPanel::kHeight) * 0.5f +
                   voxel::menu_ui::CraftPanel::row_y(0);
  click = voxel::menu_ui::inventory_click(false, fw, fh, rx + 5.0f,
                                           ry + 5.0f);
  CHECK(click.kind == Kind::Craft);
  CHECK(click.index == 0);
}

TEST_CASE("menus: the entry screen's clicks resolve engine-free") {
  using Kind = voxel::menu_ui::EntryAction::Kind;
  using Model = voxel::menu_ui::EntryModel;
  constexpr float fw = 1280.0f, fh = 720.0f;
  // The panel geometry (entry_panel at 1280x720): x=80, y=40,
  // w=1120, h=640. A stable selected world, not a PNG, enables Play.
  Model ready{false, true, false, true, 42u, nullptr};
  ready.worlds = {{7, "Watershed", 42, 1000}};
  ready.selected_world = 7;
  auto action =
      voxel::menu_ui::entry_click(ready, fw, fh, 640.0f, 392.0f);
  CHECK(action.kind == Kind::Play);
  Model no_preview = ready;
  no_preview.preview_loaded = false;
  action = voxel::menu_ui::entry_click(no_preview, fw, fh, 640.0f, 392.0f);
  CHECK(action.kind == Kind::Play);
  Model unselected = no_preview;
  unselected.selected_world = 0;
  action = voxel::menu_ui::entry_click(unselected, fw, fh, 640.0f, 392.0f);
  CHECK(action.kind == Kind::None);

  // World rows carry the manifest's stable ID; world management never depends
  // on the display name or the optional preview.
  action = voxel::menu_ui::entry_click(no_preview, fw, fh, 120.0f, 170.0f);
  CHECK(action.kind == Kind::SelectWorld);
  CHECK(action.id == 7);
  action = voxel::menu_ui::entry_click(no_preview, fw, fh, 150.0f, 550.0f);
  CHECK(action.kind == Kind::CreateWorld);
  action = voxel::menu_ui::entry_click(no_preview, fw, fh, 450.0f, 550.0f);
  CHECK(action.kind == Kind::ImportLegacy);
  action = voxel::menu_ui::entry_click(no_preview, fw, fh, 150.0f, 600.0f);
  CHECK(action.kind == Kind::RenameWorld);
  action = voxel::menu_ui::entry_click(no_preview, fw, fh, 450.0f, 600.0f);
  CHECK(action.kind == Kind::DeleteWorld);
  action = voxel::menu_ui::entry_click(unselected, fw, fh, 150.0f, 600.0f);
  CHECK(action.kind == Kind::None);
  action = voxel::menu_ui::entry_click(unselected, fw, fh, 450.0f, 600.0f);
  CHECK(action.kind == Kind::None);

  for (int i = 1; i < 6; ++i) {
    no_preview.worlds.push_back(
        {static_cast<std::uint64_t>(7 + i), "Another",
         42u + static_cast<std::uint32_t>(i), 1000});
  }
  action = voxel::menu_ui::entry_click(no_preview, fw, fh, 520.0f, 450.0f);
  CHECK(action.kind == Kind::WorldNext);
  no_preview.world_page = 1;
  action = voxel::menu_ui::entry_click(no_preview, fw, fh, 130.0f, 450.0f);
  CHECK(action.kind == Kind::WorldPrevious);
  action = voxel::menu_ui::entry_click(no_preview, fw, fh, 120.0f, 170.0f);
  CHECK(action.kind == Kind::SelectWorld);
  CHECK(action.id == 12);

  // The preview is an overlay: it never turns its old world-list area into
  // management actions, and WORLD LIST returns to the catalog.
  action = voxel::menu_ui::entry_click(ready, fw, fh, 550.0f, 130.0f);
  CHECK(action.kind == Kind::ClosePreview);
  action = voxel::menu_ui::entry_click(ready, fw, fh, 150.0f, 550.0f);
  CHECK(action.kind == Kind::None);

  // GENERATE and the seed controls retain their previous geometry.
  action = voxel::menu_ui::entry_click(ready, fw, fh, 640.0f, 276.0f);
  CHECK(action.kind == Kind::Generate);
  action = voxel::menu_ui::entry_click(ready, fw, fh, 645.0f, 190.0f);
  CHECK(action.kind == Kind::SeedDec);
  action = voxel::menu_ui::entry_click(ready, fw, fh, 700.0f, 190.0f);
  CHECK(action.kind == Kind::SeedInc);

  Model busy = ready;
  busy.generating = true;
  action = voxel::menu_ui::entry_click(busy, fw, fh, 640.0f, 392.0f);
  CHECK(action.kind == Kind::None);
  Model catalog_busy = no_preview;
  catalog_busy.catalog_busy = true;
  for (const auto& point : {std::pair{640.0f, 392.0f},
                            std::pair{120.0f, 170.0f},
                            std::pair{150.0f, 550.0f}}) {
    action = voxel::menu_ui::entry_click(catalog_busy, fw, fh, point.first,
                                         point.second);
    CHECK(action.kind == Kind::None);
  }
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
