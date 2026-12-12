// apps/voxel_game - gameplay_session.hpp: the headless game core.
//
// Owns the world, the player, the inventory, the hotbar selection and
// the mining clock - every rule that decides what a frame's input DOES
// to the game state - with no UI, no GPU and no audio inside. Extracted
// from main.cpp's controller/raycast/mining/placement block (T1.2) so
// the whole gameplay loop can be driven by scripted intents in a
// headless test (T1.3): walk, jump, mine, place, craft.
//
// The seams are explicit queues, not callbacks (the hot-path rule: no
// virtual dispatch or std::function in simulation loops):
//   - world edits record the CHUNKS whose meshes need rebuilding; the
//     shell drains take_edits() into the renderer after the tick,
//   - breaks/places record one-shot SOUND events; the audio bridge
//     drains take_sounds(),
//   - the shell ticks this only in the Playing state (the old frame's
//     modal early-returns), and the scripted benchmark synthesizes the
//     same intents the mouse would.
#pragma once

#include <cstdint>
#include <vector>

#include "input_mapper.hpp"
#include "inventory.hpp"
#include "world.hpp"

namespace voxel::session {

// A chunk whose mesh must be rebuilt (the renderer drains these).
struct ChunkEdit {
  int chunk_x;
  int chunk_y;
  int chunk_z;
};

// A one-shot to play (the audio bridge drains these). ids: 0 = break,
// 1 = place.
struct SoundEvent {
  int id;
  float gain;
  float x, y, z;
};

class Session {
 public:
  // The eye ray's reach in blocks (the DDA march limit).
  static constexpr float kReach = 7.0f;
  // Sound ids (mirrors the old play_sound constants).
  static constexpr int kSoundBreak = 0;
  static constexpr int kSoundPlace = 1;

  Session();  // includes the starter supplies (immediately playable)

  // World lifecycle: generate from a seed, or import through world()
  // (the terrain adapter's import_terrain_volume / import_png_map write
  // into the same World), then spawn().
  void generate(std::uint32_t seed) { world_.generate(seed); }
  [[nodiscard]] World& world() noexcept { return world_; }
  [[nodiscard]] const World& world() const noexcept { return world_; }
  // Places the player on the nearest dry column around the center
  // (ring search; an all-water map falls back to the seabed). Throws
  // when no solid spawn exists - the shell's setup reports it dead.
  void spawn(int origin_x = kSeedSizeX / 2, int origin_z = kSeedSizeZ / 2);
  // Production has already selected a safe column through its sampler probe.
  // ground_y is the first empty body cell; residency and support are rechecked.
  void spawn_at(int x, int ground_y, int z);

  // Inventory crafting + selection.
  [[nodiscard]] Inventory& inventory() noexcept { return inventory_; }
  [[nodiscard]] const Inventory& inventory() const noexcept {
    return inventory_;
  }
  void select_hotbar(int index);  // cancels any in-progress dig
  [[nodiscard]] int hotbar() const noexcept { return hotbar_; }
  // Exact T3.6 restore: replaces every starter/progression slot rather than
  // merging. Invalid time/selection leaves all progress unchanged.
  [[nodiscard]] bool restore_progress(const Inventory& inventory,
                                      int hotbar_slot,
                                      double game_time_seconds) noexcept;
  [[nodiscard]] double game_time_seconds() const noexcept {
    return game_time_seconds_;
  }
  // Restores the exact controller pose only when its AABB is clear in the
  // production collision view (unloaded/out-of-plan cells are solid).
  [[nodiscard]] bool restore_player_pose(
      const ws::physics3d::CharacterPose& pose) noexcept;
  // Craft by recipe index; false when materials are missing.
  [[nodiscard]] bool craft(std::size_t recipe_index);

  // One fixed-step gameplay tick: movement, hotbar keys, the target
  // raycast, held-button mining and placement. instant_dig is the
  // scripted benchmark's edit cadence (synthetic instant completion).
  void tick(const input::Intents& intents, float dt,
            bool instant_dig = false);

  // What the renderer/HUD read.
  [[nodiscard]] const Player& player() const noexcept { return player_; }
  [[nodiscard]] Player& player() noexcept { return player_; }
  [[nodiscard]] const World::RayHit& target() const noexcept {
    return target_hit_;
  }
  [[nodiscard]] const ws::gameplay::MiningSession& mining() const noexcept {
    return mining_;
  }

  // Frame-end drains. take_* clears the queue; each entry is delivered
  // exactly once.
  [[nodiscard]] std::vector<ChunkEdit> take_edits();
  [[nodiscard]] std::vector<SoundEvent> take_sounds();

 private:
  [[nodiscard]] bool overlaps_player_(int x, int y, int z) const;
  void note_edit_around(int x, int y, int z);

  World world_;
  Player player_{};
  Inventory inventory_{};
  ws::gameplay::MiningSession mining_{};
  World::RayHit target_hit_{};
  int hotbar_ = 0;
  double game_time_seconds_ = 0.0;
  std::vector<ChunkEdit> edits_;
  std::vector<SoundEvent> sounds_;
};

}  // namespace voxel::session
