// apps/voxel_game - world_loader.hpp: the title screen's map lifecycle.
//
// Wraps terrain_world_io (T1.2): the saved-map lookup, the seed, the
// async PNG generation job and the status line the entry menu paints.
// File work only - no textures (the shell uploads the preview texture
// once this reports a preview ready), no world import state (the shell
// imports into the session's world on PLAY WORLD).
#pragma once

#include <cstdint>
#include <future>
#include <memory>
#include <string>

#include "production_spawn.hpp"
#include "production_terrain.hpp"
#include "terrain_world_io.hpp"
#include "world.hpp"

namespace voxel::loader {

class WorldLoader {
 public:
  // What poll() found this frame.
  enum class State {
    Idle,        // no job in flight
    Running,     // generation still going
    PreviewReady,  // explicit preview finished; previews are on disk
    ProductionReady,  // Play pre-warm finished; sampler() is ready
    Failed,      // generation/load failed; status_ carries the reason
  };

  WorldLoader();

  [[nodiscard]] std::uint32_t seed() const noexcept { return world_seed_; }
  void set_seed(std::uint32_t seed) noexcept { world_seed_ = seed; }
  void nudge_seed(int delta) noexcept {
    world_seed_ = static_cast<std::uint32_t>(
        static_cast<std::int64_t>(world_seed_) + delta);
  }
  // Time-mixed scramble (the old randomize button's mix).
  void randomize_seed();

  [[nodiscard]] bool generating() const noexcept {
    return generation_in_progress_;
  }
  [[nodiscard]] const std::string& status() const noexcept {
    return generation_status_;
  }
  void set_status(std::string status) { generation_status_ = std::move(status); }

  // Does a saved map (PNG + metadata) exist at the generated-map path?
  [[nodiscard]] bool saved_map_available() const;

  // Regenerates the channel + combined-RGB preview files from the
  // saved map (called by LOAD SAVED PREVIEW and after generation).
  // Throws on failure; the caller reports via status.
  void build_previews();

  // Starts the async PNG generation job (a click on GENERATE while one
  // is running is ignored, as before).
  void start_generation();
  // Pre-warms production terrain without touching PNG files. Completion is
  // reported as ProductionReady; the owner thread then swaps the generator.
  // The optional origin is block-space and is used by the edge-to-edge walk.
  void start_play(
      int spawn_origin_x = 0, int spawn_origin_z = 0,
      std::uint32_t generator_version =
          terrain_world_profile::kArchipelagoGeneratorVersion);
  [[nodiscard]] std::shared_ptr<
      const ws::rgba_terrain_core::WorldSampler> sampler() const noexcept {
    return production_sampler_;
  }
  // Reuse the exact generator prepared for safe-spawn selection. Its island
  // sampler LRU stays warm when gameplay streaming begins.
  [[nodiscard]] std::shared_ptr<const ProductionTerrainGenerator>
  production_generator() const noexcept {
    return production_generator_;
  }
  [[nodiscard]] const ProductionSpawn& production_spawn() const noexcept {
    return production_spawn_;
  }
  [[nodiscard]] std::uint32_t generator_version() const noexcept {
    return production_generator_version_;
  }

  // Drives the job from the frame loop. PreviewReady fires exactly once
  // per finished job (the previews are already rebuilt); Failed likewise.
  State poll();

  // Imports the saved PNG map into the session's world (the PLAY WORLD
  // path). Throws on failure.
  void import_map(World& world) const;

  // The onetime RGBA-terrain import from the WS_VOXEL_TERRAIN_* env
  // vars (PNG + metadata authoritative; VOXELS only validates). Returns
  // an empty string on success, or the failure to log (the shell then
  // goes dead). Used by the terrain-import test entry point.
  [[nodiscard]] static std::string import_env_terrain(
      World& world, const char* png_path, const char* meta_path,
      const char* voxels_path);

  // True when any WS_VOXEL_TERRAIN_* env var names a file (the
  // onetime terrain-import entry point is requested).
  [[nodiscard]] static bool env_terrain_requested(const char* png_var,
                                                  const char* meta_var,
                                                  const char* voxels_var);

 private:
  struct Preparation {
    std::shared_ptr<ProductionTerrainGenerator> generator;
    ProductionSpawn spawn{};
  };

  std::uint32_t world_seed_ = 0xC0FFEEu;
  bool generation_in_progress_ = false;
  std::future<Preparation> generation_job_{};
  std::shared_ptr<const ws::rgba_terrain_core::WorldSampler> production_sampler_;
  std::shared_ptr<ProductionTerrainGenerator> production_generator_;
  ProductionSpawn production_spawn_{};
  std::uint32_t production_generator_version_ =
      terrain_world_profile::kLegacyGeneratorVersion;
  bool play_requested_ = false;
  std::string generation_status_;
};

}  // namespace voxel::loader
