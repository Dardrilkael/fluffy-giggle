#pragma once

#include <cstdint>
#include <cstddef>
#include <filesystem>
#include <string>

#include "terrain_import.hpp"

namespace ws::rgba_terrain_core {
class WorldSampler;
struct TerrainSettings;
struct WorldDataMapImages;
}

namespace voxel::terrain_world_io {

struct MapFiles {
  std::filesystem::path png;
  std::filesystem::path metadata;
  std::filesystem::path channel_preview;
  std::filesystem::path rgb_preview;
  std::filesystem::path diagnostics_directory;
  std::filesystem::path data_maps_directory;
};

// Stable app-data location used by the title screen's Generate/Load actions.
// On Android the app changes its working directory to internalDataPath.
[[nodiscard]] MapFiles generated_map_files();

// Pure serialization seams, kept app-owned so identity output can be tested
// without generating a whole terrain plan or touching the filesystem.
[[nodiscard]] std::string maps_manifest_text(
    const ws::rgba_terrain_core::WorldDataMapImages& maps,
    std::size_t width, std::size_t depth,
    const ws::rgba_terrain_core::TerrainSettings& settings,
    std::uint64_t seed);
[[nodiscard]] std::string metadata_text(std::uint64_t seed);

// Generates the compatible RGBA v2 PNG, sidecar, diagnostic previews,
// and lossless typed world maps. New voxel worlds use the typed maps. The game
// currently uses native 256x256 X/Z
// resolution; one map pixel corresponds to one horizontal metre (one block).
void generate_png_map(const MapFiles& files, std::uint32_t seed);
// Shares the caller's already-cached production plan with normal Play.
void generate_png_map(const MapFiles& files,
                      const ws::rgba_terrain_core::WorldSampler& sampler);

// Writes a display-only 2x2 grayscale sheet of the PNG's exact R, G, B and A
// bytes. The authoritative terrain PNG and its encoded pixels are untouched.
void generate_channel_preview_png(const MapFiles& files);

// Writes a display-only RGB image using the original R, G and B bytes
// unchanged as visible color channels; source PNG and alpha data are untouched.
void generate_combined_rgb_preview_png(const MapFiles& files);

// Reconstructs voxels from typed maps when present (RGBA v2 fallback) and
// imports them into the game.
// The .rgba-voxels file is intentionally not required or written here.
[[nodiscard]] TerrainImportReport import_png_map(
    World& world, const MapFiles& files);

}  // namespace voxel::terrain_world_io
