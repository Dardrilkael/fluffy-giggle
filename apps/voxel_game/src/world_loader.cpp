// apps/voxel_game - world_loader.cpp: see world_loader.hpp.
#include "world_loader.hpp"

#include <algorithm>
#include <cstdlib>
#include <chrono>
#include <filesystem>
#include <format>
#include <stdexcept>
#include <system_error>

#include <ws/core/log.hpp>
#include <ws/rgba_terrain_core/metadata.hpp>
#include <ws/rgba_terrain_core/rgba_terrain.hpp>
#include <ws/rgba_terrain_core/voxel_file.hpp>
#include <ws/rgba_terrain_core/voxel_validation.hpp>

#include "terrain_import.hpp"

namespace voxel::loader {

WorldLoader::WorldLoader()
    : generation_status_(
          "Choose a seed and press PLAY WORLD, or generate an optional PNG preview.") {}

void WorldLoader::randomize_seed() {
  const auto ticks =
      std::chrono::steady_clock::now().time_since_epoch().count();
  world_seed_ = static_cast<std::uint32_t>(
      static_cast<std::uint64_t>(ticks) ^
      (static_cast<std::uint64_t>(ticks) >> 32u) ^
      (static_cast<std::uint64_t>(world_seed_) * 0x9E3779B97F4A7C15ull));
}

bool WorldLoader::saved_map_available() const {
  const auto files = terrain_world_io::generated_map_files();
  std::error_code error;
  const bool png = std::filesystem::is_regular_file(files.png, error);
  if (error || !png) return false;
  error.clear();
  return std::filesystem::is_regular_file(files.metadata, error) &&
         !error;
}

void WorldLoader::build_previews() {
  const auto files = terrain_world_io::generated_map_files();
  terrain_world_io::generate_channel_preview_png(files);
  terrain_world_io::generate_combined_rgb_preview_png(files);
}

void WorldLoader::start_generation() {
  if (generation_in_progress_) return;
  const auto files = terrain_world_io::generated_map_files();
  const std::uint32_t seed = world_seed_;
  generation_status_ = "Generating an optional 256 x 256 PNG preview...";
  generation_in_progress_ = true;
  play_requested_ = false;
  try {
    generation_job_ = std::async(std::launch::async, [files, seed]() {
      auto sampler = make_production_sampler(seed);
      terrain_world_io::generate_png_map(files, *sampler);
      auto generator = std::make_shared<ProductionTerrainGenerator>(
          sampler, terrain_world_profile::settings(),
          terrain_world_profile::layout(),
          terrain_world_profile::kLegacyGeneratorVersion);
      return Preparation{std::move(generator), {}};
    });
  } catch (const std::exception& exception) {
    generation_in_progress_ = false;
    generation_status_ = std::string("Could not start generation: ") +
                         exception.what();
  }
}

void WorldLoader::start_play(int spawn_origin_x, int spawn_origin_z,
                             std::uint32_t generator_version) {
  if (generation_in_progress_) return;
  const std::uint32_t seed = world_seed_;
  if (generator_version != terrain_world_profile::kLegacyGeneratorVersion &&
      generator_version != terrain_world_profile::kArchipelagoGeneratorVersion) {
    generation_status_ = "Cannot open world: unsupported terrain generator version.";
    return;
  }
  generation_status_ = generator_version ==
                               terrain_world_profile::kArchipelagoGeneratorVersion
      ? "Preparing deterministic archipelago..."
      : "Preparing legacy finite terrain (one-time hydrology pre-warm)...";
  generation_in_progress_ = true;
  play_requested_ = true;
  try {
    generation_job_ = std::async(std::launch::async,
                                 [seed, spawn_origin_x, spawn_origin_z,
                                  generator_version]() {
      const bool archipelago = generator_version ==
          terrain_world_profile::kArchipelagoGeneratorVersion;
      auto sampler = archipelago
          ? make_archipelago_seed_sampler(seed)
          : make_production_sampler(seed);
      int spawn_x = spawn_origin_x;
      int spawn_z = spawn_origin_z;
      if (archipelago) {
        const IslandLayout layout{seed};
        const auto start_island = layout.cell(0, 0);
        if (!start_island) {
          throw std::runtime_error("starting island is missing from the deterministic layout");
        }
        spawn_x = static_cast<int>(start_island->origin_x +
                                   IslandLayout::kIslandSize / 2);
        spawn_z = static_cast<int>(start_island->origin_z +
                                   IslandLayout::kIslandSize / 2);
      } else {
        ws::rgba_terrain_core::WorldDataMapImages maps;
        const auto start = std::chrono::steady_clock::now();
        (void)sampler->generate_rgba_region(
            terrain_world_profile::kPreviewOriginX,
            terrain_world_profile::kPreviewOriginZ, 1, 1,
            terrain_world_profile::settings(), nullptr, nullptr, &maps);
        ws::core::info("voxel: legacy production hydrology pre-warm {:.2f} ms",
                       std::chrono::duration<double, std::milli>(
                           std::chrono::steady_clock::now() - start).count());
      }
      auto generator = std::make_shared<ProductionTerrainGenerator>(
          sampler, terrain_world_profile::settings(),
          terrain_world_profile::layout(), generator_version);
      auto spawn = find_production_spawn(*generator, spawn_x, spawn_z);
      if (!spawn) {
        throw std::runtime_error(spawn.error().message);
      }
      ws::core::info("voxel: production spawn selected at {}, {}, {}",
                     spawn->x, spawn->ground_y, spawn->z);
      return Preparation{std::move(generator), *spawn};
    });
  } catch (const std::exception& exception) {
    generation_in_progress_ = false;
    play_requested_ = false;
    generation_status_ = std::string("Could not start world generation: ") +
                         exception.what();
  }
}

WorldLoader::State WorldLoader::poll() {
  if (!generation_in_progress_ || !generation_job_.valid()) {
    return State::Idle;
  }
  if (generation_job_.wait_for(std::chrono::seconds(0)) !=
      std::future_status::ready) {
    return State::Running;
  }

  generation_in_progress_ = false;
  try {
    auto prepared = generation_job_.get();
    production_generator_ = std::move(prepared.generator);
    if (!production_generator_) {
      throw std::runtime_error("world preparation returned no production generator");
    }
    production_sampler_ = production_generator_->sampler();
    production_spawn_ = prepared.spawn;
    production_generator_version_ = production_generator_->generator_version();
    if (play_requested_) {
      play_requested_ = false;
      generation_status_ = "Production terrain ready. Streaming spawn area...";
      return State::ProductionReady;
    }
    build_previews();
    generation_status_ = "Optional PNG preview ready. Play uses direct terrain generation.";
    return State::PreviewReady;
  } catch (const std::exception& exception) {
    play_requested_ = false;
    generation_status_ = std::string("Generation/load failed: ") +
                         exception.what();
    ws::core::error("voxel: {}", generation_status_);
    return State::Failed;
  }
}

void WorldLoader::import_map(World& world) const {
  const auto files = terrain_world_io::generated_map_files();
  (void)terrain_world_io::import_png_map(world, files);
}

bool WorldLoader::env_terrain_requested(const char* png_var,
                                        const char* meta_var,
                                        const char* voxels_var) {
  // MSVC deprecates getenv (C4996) over CRT-internal mutation concerns;
  // a menu-time read of the documented import opt-ins is the portable
  // POSIX spelling - suppressed scoped, not blanket-banned via
  // _CRT_SECURE_NO_WARNINGS (ws::ui's app.cpp carries the reasoning;
  // the TU-level define this split out of main.cpp dropped did the same
  // job less precisely).
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4996)
#endif
  const char* png = std::getenv(png_var);
  const char* meta = std::getenv(meta_var);
  const char* voxels = std::getenv(voxels_var);
#if defined(_MSC_VER)
#pragma warning(pop)
#endif
  return (png != nullptr && png[0] != '\0') ||
         (meta != nullptr && meta[0] != '\0') ||
         (voxels != nullptr && voxels[0] != '\0');
}

std::string WorldLoader::import_env_terrain(World& world,
                                            const char* png_path,
                                            const char* meta_path,
                                            const char* voxels_path) {
  const bool has_png = png_path != nullptr && png_path[0] != '\0';
  const bool has_meta = meta_path != nullptr && meta_path[0] != '\0';
  const bool has_voxels =
      voxels_path != nullptr && voxels_path[0] != '\0';
  if (!has_png || !has_meta) {
    return std::string("RGBA terrain import requires "
                       "WS_VOXEL_TERRAIN_PNG and WS_VOXEL_TERRAIN_META; "
                       "WS_VOXEL_TERRAIN_VOXELS is optional for validation");
  }
  try {
    const auto metadata = ws::rgba_terrain_core::load_metadata(meta_path);
    const auto image =
        ws::rgba_terrain_core::load_rgba_image(png_path);
    const auto terrain = ws::rgba_terrain_core::generate_voxel_volume(
        image, metadata.layout, metadata.settings);

    // PNG + metadata are authoritative. The persisted voxel file is
    // only an optional validation artifact; it never supplies the world.
    if (has_voxels) {
      const auto stored =
          ws::rgba_terrain_core::read_voxel_file(voxels_path);
      if (!stored) {
        throw std::runtime_error(stored.error().message);
      }
      const auto validation =
          ws::rgba_terrain_core::compare_voxel_volumes(terrain, *stored);
      if (!validation.exact_match()) {
        throw std::runtime_error(
            std::format("optional voxel artifact does not exactly match "
                        "PNG + metadata (mismatched voxels: {0})",
                        validation.mismatched_voxels));
      }
      ws::core::info(
          "voxel: optional voxel artifact validated ({0} voxels)",
          validation.compared_voxels);
    }

    const auto imported = import_terrain_volume(world, terrain);
    if (!imported) {
      throw std::runtime_error(imported.error().message);
    }
    ws::core::info(
        "voxel: reconstructed and imported RGBA terrain {0}x{1}x{2} "
        "from PNG + metadata ({3} voxels, {4} columns)",
        terrain.width, terrain.depth, terrain.height,
        imported->voxel_count, imported->column_count);
    const auto populated_biome_types = std::count_if(
        imported->biome_columns.begin(), imported->biome_columns.end(),
        [](std::uint64_t columns) { return columns != 0; });
    ws::core::info("voxel: imported {0} populated biome types",
                   populated_biome_types);
    return {};
  } catch (const std::exception& exception) {
    return std::string("RGBA terrain import failed: ") + exception.what();
  }
}

}  // namespace voxel::loader
