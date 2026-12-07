// apps/voxel_game - gameplay_session.cpp: the headless game core's
// implementation. See gameplay_session.hpp for the module's contract.
#include "gameplay_session.hpp"

#include <stdexcept>

#include "item_defs.hpp"

namespace voxel::session {

Session::Session() {
  // Starter supplies make the sandbox immediately playable; all later
  // blocks must be gathered or crafted.
  (void)inventory_.add(Item::grass, 32);
  (void)inventory_.add(Item::dirt, 32);
  (void)inventory_.add(Item::stone, 32);
  (void)inventory_.add(Item::wood, 16);
  (void)inventory_.add(Item::sand, 16);
}

void Session::spawn() {
  // Spawn at the seed region's centre. The region is a LOADER choice, not
  // a world extent, so the probe below asks the world's loaded set rather
  // than a bounds test that no longer exists.
  const int origin_x = kSeedSizeX / 2;
  const int origin_z = kSeedSizeZ / 2;
  int spawn_x = -1;
  int spawn_z = -1;
  int surface = -1;

  // Search outward in deterministic square rings. Water is walk-through
  // in this game but has no swimming yet, so prefer the nearest dry column.
  const auto try_column = [&](int x, int z) {
    const auto cell = ws::world::block_of(x, 0, z, kChunkSizeX, kChunkSizeZ);
    if (!world_.has_chunk(cell.chunk.x, cell.chunk.z)) {
      return false;  // an unloaded column has no surface to stand on
    }
    const int candidate_surface = world_.surface_height(x, z);
    if (candidate_surface < 0 ||
        candidate_surface + 1 >= kChunkSizeY ||
        world_.block_at(x, candidate_surface + 1, z) == Block::water) {
      return false;
    }
    spawn_x = x;
    spawn_z = z;
    surface = candidate_surface;
    return true;
  };

  const int max_radius = kSeedSizeX + kSeedSizeZ;
  for (int radius = 0; radius < max_radius && spawn_x < 0; ++radius) {
    for (int dx = -radius; dx <= radius && spawn_x < 0; ++dx) {
      if (try_column(origin_x + dx, origin_z - radius)) break;
      if (radius != 0 &&
          try_column(origin_x + dx, origin_z + radius)) break;
    }
    for (int dz = -radius + 1; dz < radius && spawn_x < 0; ++dz) {
      if (try_column(origin_x - radius, origin_z + dz)) break;
      if (radius != 0 &&
          try_column(origin_x + radius, origin_z + dz)) break;
    }
  }

  // An all-water map is unusual but still playable: fall back to the
  // center's solid seabed rather than refusing to start the world.
  if (spawn_x < 0) {
    spawn_x = origin_x;
    spawn_z = origin_z;
    surface = world_.surface_height(spawn_x, spawn_z);
  }
  if (surface < 0 || surface + 1 >= kChunkSizeY) {
    throw std::runtime_error("the generated world has no solid spawn surface");
  }

  const ws::math::Vec3 spawn{
      static_cast<float>(spawn_x) + 0.5f,
      static_cast<float>(surface) + 1.0f + player_.tuning_half_height(),
      static_cast<float>(spawn_z) + 0.5f};
  if (!player_.spawn(spawn)) {
    throw std::runtime_error("could not place the player in the generated world");
  }
  target_hit_ = {};
}

void Session::select_hotbar(int index) {
  if (index < 0 || index >= hotbar::kSlots) return;
  hotbar_ = index;
  mining_.cancel();  // tool swap cancels any in-progress dig
}

bool Session::craft(std::size_t recipe_index) {
  if (recipe_index >= kRecipes.size()) return false;
  return craft_recipe(inventory_, kRecipes[recipe_index]);
}

void Session::tick(const input::Intents& intents, float dt,
                   bool instant_dig) {
  // --- the controller tick -------------------------------------------------
  player_.tick(intents.move, dt, world_.collision_grid());

  // --- hotbar selection keys (1-9) ----------------------------------------
  if (intents.hotbar_select >= 0) {
    select_hotbar(intents.hotbar_select);
  }

  // --- target ray ------------------------------------------------------------
  const auto eye = player_.eye_position();
  const auto look = player_.look_direction();
  const float origin[3] = {eye.x, eye.y, eye.z};
  const float direction[3] = {look.x, look.y, look.z};
  target_hit_ = world_.raycast(origin, direction, kReach);

  // --- held-LMB mining (milestone 3) --------------------------------------
  // The session owns the clock; the app owns the button and the ray.
  // Cancel on: release, target change, lost reach, hotbar switch, or any
  // modal UI (the shell does not tick while modal).
  if (intents.mine_held && target_hit_.hit) {
    const auto& hit = target_hit_;
    const auto block = world_.block_at(hit.cell.x, hit.cell.y, hit.cell.z);
    const auto dig = dig_target(block);
    const auto& held = inventory_.slot(static_cast<std::size_t>(hotbar_));
    const auto& tool = capability_of(held.item);
    const auto result = ws::gameplay::get_dig_result(dig, tool);
    // Pack the target cell into a single key for the mining clock.
    const auto key =
        (static_cast<std::uint64_t>(static_cast<std::uint32_t>(hit.cell.x))
         << 32) |
        (static_cast<std::uint64_t>(static_cast<std::uint32_t>(hit.cell.y))
         << 16) |
        static_cast<std::uint64_t>(static_cast<std::uint32_t>(hit.cell.z));

    if (instant_dig) {
      // Benchmark: synthetic instant completion to preserve edit cadence.
      mining_.cancel();
      mining_.update(999.0f, key, result);
    } else {
      mining_.update(dt, key, result);
    }

    if (mining_.take_completion()) {
      // Break the block.
      if (world_.set_block(hit.cell.x, hit.cell.y, hit.cell.z,
                           Block::air)) {
        // Credit drops only when the tool can harvest.
        if (result.can_harvest) {
          const auto& def = block_def(block);
          if (def.drop_count > 0) {
            (void)inventory_.add(def.drop, def.drop_count);
          }
        }
        // Damage the held tool.
        if (result.wear_cost > 0) {
          auto& slot =
              inventory_.mutable_slot(static_cast<std::size_t>(hotbar_));
          if (damage_tool(slot, tool.max_wear, result.wear_cost)) {
            // Tool broke - the slot is now empty.
          }
        }
        note_edit_around(hit.cell.x, hit.cell.z);
        sounds_.push_back(SoundEvent{
            kSoundBreak, 0.9f,
            static_cast<float>(hit.cell.x) + 0.5f,
            static_cast<float>(hit.cell.y) + 0.5f,
            static_cast<float>(hit.cell.z) + 0.5f});
      }
    }
  } else {
    mining_.cancel();
  }

  // --- placement (RMB) - tools place nothing ------------------------------
  if (intents.place && target_hit_.hit) {
    const auto& hit = target_hit_;
    const int px = hit.cell.x + hit.normal.x;
    const int py = hit.cell.y + hit.normal.y;
    const int pz = hit.cell.z + hit.normal.z;
    const auto& selected =
        inventory_.slot(static_cast<std::size_t>(hotbar_));
    Block place{};
    const bool placeable = !selected.empty() &&
                           !is_tool_item(selected.item) &&
                           items::to_block(selected.item, place);
    if (placeable && world_.block_at(px, py, pz) == Block::air &&
        !overlaps_player_(px, py, pz)) {
      if (world_.set_block(px, py, pz, place)) {
        (void)inventory_.remove_from_slot(
            static_cast<std::size_t>(hotbar_), 1);
        note_edit_around(px, pz);
        sounds_.push_back(SoundEvent{
            kSoundPlace, 0.8f, static_cast<float>(px) + 0.5f,
            static_cast<float>(py) + 0.5f, static_cast<float>(pz) + 0.5f});
      }
    }
  }
}

std::vector<ChunkEdit> Session::take_edits() {
  std::vector<ChunkEdit> out;
  out.swap(edits_);
  return out;
}

std::vector<SoundEvent> Session::take_sounds() {
  std::vector<SoundEvent> out;
  out.swap(sounds_);
  return out;
}

bool Session::overlaps_player_(int x, int y, int z) const {
  const auto box = player_.bounds();
  const ws::physics3d::Aabb block{
      ws::math::Vec3{static_cast<float>(x), static_cast<float>(y),
                     static_cast<float>(z)},
      ws::math::Vec3{static_cast<float>(x + 1), static_cast<float>(y + 1),
                     static_cast<float>(z + 1)}};
  return box.max.x > block.min.x && box.min.x < block.max.x &&
         box.max.y > block.min.y && box.min.y < block.max.y &&
         box.max.z > block.min.z && box.min.z < block.max.z;
}

void Session::note_edit_around(int x, int z) {
  // ws::world::block_of, not raw / and %: C++ truncates toward zero, so
  // (-1) / 16 == 0 would attribute a block at world x = -1 to chunk 0 and
  // rebuild the WRONG chunk's mesh (and x % 16 == -15 never matched a
  // seam condition, so the neighbor would be missed entirely). The
  // floor-division split puts it in chunk -1 at local 15, where it belongs.
  const auto cell =
      ws::world::block_of(x, 0, z, kChunkSizeX, kChunkSizeZ);
  const int cx = cell.chunk.x;
  const int cz = cell.chunk.z;
  edits_.push_back(ChunkEdit{cx, cz});
  // If the block sits on a chunk boundary, rebuild the neighbor too. The
  // neighbor is queued by has_chunk rather than a fixed extent: a seam
  // against an unloaded chunk owes no rebuild, and the neighbor's own
  // load (T2.3) is what will mesh it.
  const auto queue_neighbor = [&](int ncx, int ncz) {
    if (world_.has_chunk(ncx, ncz)) edits_.push_back(ChunkEdit{ncx, ncz});
  };
  if (cell.x == 0) queue_neighbor(cx - 1, cz);
  if (cell.x == kChunkSizeX - 1) queue_neighbor(cx + 1, cz);
  if (cell.z == 0) queue_neighbor(cx, cz - 1);
  if (cell.z == kChunkSizeZ - 1) queue_neighbor(cx, cz + 1);
}

}  // namespace voxel::session
