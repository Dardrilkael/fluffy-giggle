#include "terrain_world_io.hpp"
#include "terrain_world_profile.hpp"

#include <ws/image/image.hpp>
#include <ws/rgba_terrain_core/metadata.hpp>
#include <ws/rgba_terrain_core/rgba_terrain.hpp>
#include <ws/rgba_terrain_core/world_sampler.hpp>

#include <algorithm>
#include <cstdint>
#include <array>
#include <fstream>
#include <iomanip>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace voxel::terrain_world_io {
namespace {

[[nodiscard]] std::vector<std::uint8_t> flatten_rgba(
    const ws::rgba_terrain_core::RgbaImage& image) {
  std::vector<std::uint8_t> bytes;
  bytes.reserve(image.pixels.size() * 4u);
  for (const auto& pixel : image.pixels) {
    bytes.push_back(pixel.r);
    bytes.push_back(pixel.g);
    bytes.push_back(pixel.b);
    bytes.push_back(pixel.a);
  }
  return bytes;
}

void write_diagnostic_png(
    const std::filesystem::path& path,
    const ws::rgba_terrain_core::RgbaImage& image) {
  const auto bytes = flatten_rgba(image);
  const auto status = ws::image::write_rgba8_png_file(
      path.string(), static_cast<std::uint32_t>(image.width),
      static_cast<std::uint32_t>(image.height), bytes);
  if (!status) {
    throw std::runtime_error(
        "could not write terrain diagnostic PNG '" + path.string() +
        "': " + status.error().message);
  }
}


void write_gray16_map(
    const std::filesystem::path& path,
    const ws::rgba_terrain_core::WorldScalar16Map& map) {
  const auto status = ws::image::write_gray16_png_file(
      path.string(), static_cast<std::uint32_t>(map.width),
      static_cast<std::uint32_t>(map.height), map.pixels);
  if (!status) {
    throw std::runtime_error("could not write 16-bit world map '" +
                             path.string() + "': " + status.error().message);
  }
}

void write_gray8_map(
    const std::filesystem::path& path,
    const ws::rgba_terrain_core::WorldCategory8Map& map) {
  const auto status = ws::image::write_gray8_png_file(
      path.string(), static_cast<std::uint32_t>(map.width),
      static_cast<std::uint32_t>(map.height), map.pixels);
  if (!status) {
    throw std::runtime_error("could not write categorical world map '" +
                             path.string() + "': " + status.error().message);
  }
}

void write_watershed_ids(
    const std::filesystem::path& path,
    const ws::rgba_terrain_core::WorldIdentifier32Map& map) {
  std::filesystem::create_directories(path.parent_path());
  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  if (!output) {
    throw std::runtime_error("could not create watershed ID map: " + path.string());
  }
  // Explicit little-endian serialization; never depend on host byte order.
  std::array<std::uint8_t, 4> bytes{};
  for (const std::uint32_t value : map.pixels) {
    bytes[0] = static_cast<std::uint8_t>(value & 0xFFu);
    bytes[1] = static_cast<std::uint8_t>((value >> 8u) & 0xFFu);
    bytes[2] = static_cast<std::uint8_t>((value >> 16u) & 0xFFu);
    bytes[3] = static_cast<std::uint8_t>((value >> 24u) & 0xFFu);
    output.write(reinterpret_cast<const char*>(bytes.data()),
                 static_cast<std::streamsize>(bytes.size()));
  }
  output.flush();
  if (!output) {
    throw std::runtime_error("could not finish watershed ID map: " + path.string());
  }
}


[[nodiscard]] ws::rgba_terrain_core::WorldScalar16Map read_gray16_map(
    const std::filesystem::path& path, std::size_t expected_width,
    std::size_t expected_height) {
  const auto loaded = ws::image::load_gray16_png_file(path.string());
  if (!loaded) {
    throw std::runtime_error("could not load typed terrain map '" +
                             path.string() + "': " + loaded.error().message);
  }
  const auto& source = *loaded;
  if (source.width != expected_width || source.height != expected_height) {
    throw std::runtime_error("typed terrain map has unexpected dimensions: " +
                             path.string());
  }
  return {source.width, source.height, source.pixels};
}

[[nodiscard]] ws::rgba_terrain_core::WorldCategory8Map read_gray8_map(
    const std::filesystem::path& path, std::size_t expected_width,
    std::size_t expected_height) {
  const auto loaded = ws::image::load_file(path.string());
  if (!loaded) {
    throw std::runtime_error("could not load categorical terrain map '" +
                             path.string() + "': " + loaded.error().message);
  }
  const auto& source = *loaded;
  if (!source.valid() || source.channels != 1u ||
      source.width != expected_width || source.height != expected_height) {
    throw std::runtime_error("categorical terrain map is not a matching 8-bit grayscale image: " +
                             path.string());
  }
  return {source.width, source.height, source.pixels};
}

[[nodiscard]] ws::rgba_terrain_core::WorldDataMapImages load_game_world_maps(
    const std::filesystem::path& directory,
    std::size_t width, std::size_t depth) {
  ws::rgba_terrain_core::WorldDataMapImages maps;
  maps.elevation = read_gray16_map(directory / "elevation.png", width, depth);
  maps.lake_bed_elevation =
      read_gray16_map(directory / "lake-bed-elevation.png", width, depth);
  maps.mountain_strength =
      read_gray16_map(directory / "mountain-strength.png", width, depth);
  maps.material_id = read_gray8_map(directory / "material-id.png", width, depth);
  maps.biome_id = read_gray8_map(directory / "biome-id.png", width, depth);
  maps.feature_flags =
      read_gray8_map(directory / "feature-flags.png", width, depth);
  maps.ocean_mask = read_gray8_map(directory / "ocean-mask.png", width, depth);
  maps.lake_mask = read_gray8_map(directory / "lake-mask.png", width, depth);
  maps.river_strength = read_gray16_map(directory / "river-strength.png", width, depth);
  maps.river_influence = read_gray16_map(directory / "river-influence.png", width, depth);
  maps.stream_order = read_gray8_map(directory / "stream-order.png", width, depth);
  return maps;
}

}  // namespace

[[nodiscard]] std::string maps_manifest_text(
    const ws::rgba_terrain_core::WorldDataMapImages& maps,
    std::size_t width, std::size_t depth,
    const ws::rgba_terrain_core::TerrainSettings& settings,
    std::uint64_t seed) {
  std::ostringstream json;
  json << std::setprecision(17);
  json
      << "{\n"
      << "  \"schema_version\": 1,\n"
      << "  \"width\": " << width << ",\n"
      << "  \"height\": " << depth << ",\n"
      << "  \"origin_world\": [" << terrain_world_profile::kPreviewOriginX
      << ", " << terrain_world_profile::kPreviewOriginZ << "],\n"
      << "  \"coordinate_convention\": \"X east, Z south; row-major; pixel (0,0) is the recorded origin_world\",\n"
      << "  \"horizontal_scale_m_per_pixel\": 1.0,\n"
      << "  \"world_extent_m\": [" << terrain_world_profile::kProductionWidth
      << ", " << terrain_world_profile::kProductionDepth << "],\n"
      << "  \"world_seed\": " << seed << ",\n"
      << "  \"generator\": \"" << terrain_world_profile::kGeneratorIdentity << "\",\n"
      << "  \"generator_version\": " << terrain_world_profile::kTerrainMapGeneratorVersion << ",\n"
      << "  \"content_version\": " << terrain_world_profile::kContentVersion << ",\n"
      << "  \"maps\": [\n";

  struct Entry {
    const char* file;
    const char* semantic;
    const char* units;
    const char* encoding;
    double minimum;
    double maximum;
    int bit_depth;
  };
  const std::array<Entry, 17> continuous{{
      {"elevation.png", "surface elevation", "m", "linear_unorm16", settings.min_height, settings.max_height, 16},
      {"lake-bed-elevation.png", "terrain elevation beneath inland lakes", "m", "linear_unorm16", settings.min_height, settings.max_height, 16},
      {"mountain-strength.png", "normalized mountain-system strength", "unitless", "linear_unorm16", 0.0, 1.0, 16},
      {"temperature.png", "surface air temperature", "degC", "linear_unorm16", maps.temperature_min_c, maps.temperature_max_c, 16},
      {"humidity.png", "moisture availability index (not relative humidity)", "unitless", "linear_unorm16", 0.0, 1.0, 16},
      {"precipitation.png", "normalized precipitation", "unitless", "linear_unorm16", 0.0, 1.0, 16},
      {"orographic-lift.png", "orographic lift", "unitless", "linear_unorm16", 0.0, 1.0, 16},
      {"rain-shadow.png", "rain-shadow strength", "unitless", "linear_unorm16", 0.0, 1.0, 16},
      {"ocean-moisture.png", "ocean moisture contribution", "unitless", "linear_unorm16", 0.0, 1.0, 16},
      {"flow-accumulation.png", "precipitation-derived flow accumulation", "routing-cell equivalents",
       maps.flow_accumulation_log_encoded ? "log1p_unorm16" : "linear_unorm16",
       0.0, maps.flow_accumulation_max, 16},
      {"river-strength.png", "river strength", "unitless", "linear_unorm16", 0.0, 1.0, 16},
      {"lake-depth.png", "lake depth", "m", "linear_unorm16", 0.0, maps.lake_depth_max_m, 16},
      {"river-influence.png", "river landform influence", "unitless", "linear_unorm16", 0.0, 1.0, 16},
      {"mountain-peak-distance.png", "distance from mountain peak systems", "m", "linear_unorm16", 0.0, maps.mountain_peak_distance_max_m, 16},
      {"hydraulic-erosion-delta.png", "hydraulic elevation change", "normalized elevation fraction", "signed_unorm16_midpoint_32768", -maps.hydraulic_delta_max, maps.hydraulic_delta_max, 16},
      {"thermal-erosion-delta.png", "thermal elevation change", "normalized elevation fraction", "signed_unorm16_midpoint_32768", -maps.thermal_delta_max, maps.thermal_delta_max, 16},
      {"fluvial-terrain-delta.png", "fluvial landform elevation change", "normalized elevation fraction", "signed_unorm16_midpoint_32768", -maps.fluvial_delta_max, maps.fluvial_delta_max, 16},
  }};
  for (const auto& item : continuous) {
    json << "    {\"file\": \"" << item.file << "\", \"semantic\": \""
         << item.semantic << "\", \"bit_depth\": " << item.bit_depth
         << ", \"units\": \"" << item.units << "\", \"encoding\": \""
         << item.encoding << "\", \"minimum\": " << item.minimum
         << ", \"maximum\": " << item.maximum << "},\n";
  }
  const std::array<Entry, 9> categorical{{
      {"ocean-mask.png", "ocean mask (0=land, 1=ocean)", "category", "raw_u8", 0, 1, 8},
      {"biome-id.png", "biome identifier", "category ID", "raw_u8", 0, 255, 8},
      {"ecosystem-id.png", "ecosystem identifier", "category ID", "raw_u8", 0, 255, 8},
      {"material-id.png", "surface material identifier", "category ID", "raw_u8", 0, 15, 8},
      {"feature-flags.png", "surface feature bit flags", "bit field", "raw_u8", 0, 255, 8},
      {"drainage-direction.png", "D8 drainage direction (0..7; 255=sink)", "category", "raw_u8", 0, 255, 8},
      {"stream-order.png", "Strahler stream order", "order", "raw_u8", 0, 255, 8},
      {"river-class.png", "river class (0=none, 1=stream, 2=river, 3=major)", "category", "raw_u8", 0, 3, 8},
      {"lake-mask.png", "inland lake mask (0=no, 1=yes)", "category", "raw_u8", 0, 1, 8},
  }};
  for (const auto& item : categorical) {
    json << "    {\"file\": \"" << item.file << "\", \"semantic\": \""
         << item.semantic << "\", \"bit_depth\": " << item.bit_depth
         << ", \"units\": \"" << item.units << "\", \"encoding\": \""
         << item.encoding << "\", \"minimum\": " << item.minimum
         << ", \"maximum\": " << item.maximum << "},\n";
  }
  json
      << "    {\"file\": \"watershed-ids.u32le\", \"semantic\": \"stable watershed outlet identifier\", "
      << "\"bit_depth\": 32, \"units\": \"unsigned ID\", \"encoding\": \"u32le row-major binary\", "
      << "\"minimum\": 0, \"maximum\": 4294967295}\n"
      << "  ]\n"
      << "}\n";
  return json.str();
}

namespace {

void write_world_data_maps(
    const std::filesystem::path& directory,
    const ws::rgba_terrain_core::WorldDataMapImages& maps,
    std::size_t width, std::size_t depth,
    const ws::rgba_terrain_core::TerrainSettings& settings,
    std::uint64_t seed) {
  std::filesystem::create_directories(directory);
#define WS_WRITE_GRAY16(name, filename) write_gray16_map(directory / filename, maps.name)
  WS_WRITE_GRAY16(elevation, "elevation.png");
  WS_WRITE_GRAY16(lake_bed_elevation, "lake-bed-elevation.png");
  WS_WRITE_GRAY16(mountain_strength, "mountain-strength.png");
  WS_WRITE_GRAY16(temperature, "temperature.png");
  WS_WRITE_GRAY16(humidity, "humidity.png");
  WS_WRITE_GRAY16(precipitation, "precipitation.png");
  WS_WRITE_GRAY16(orographic_lift, "orographic-lift.png");
  WS_WRITE_GRAY16(rain_shadow, "rain-shadow.png");
  WS_WRITE_GRAY16(ocean_moisture, "ocean-moisture.png");
  WS_WRITE_GRAY16(flow_accumulation, "flow-accumulation.png");
  WS_WRITE_GRAY16(river_strength, "river-strength.png");
  WS_WRITE_GRAY16(lake_depth, "lake-depth.png");
  WS_WRITE_GRAY16(river_influence, "river-influence.png");
  WS_WRITE_GRAY16(mountain_peak_distance, "mountain-peak-distance.png");
  WS_WRITE_GRAY16(hydraulic_erosion_delta, "hydraulic-erosion-delta.png");
  WS_WRITE_GRAY16(thermal_erosion_delta, "thermal-erosion-delta.png");
  WS_WRITE_GRAY16(fluvial_terrain_delta, "fluvial-terrain-delta.png");
#undef WS_WRITE_GRAY16
#define WS_WRITE_GRAY8(name, filename) write_gray8_map(directory / filename, maps.name)
  WS_WRITE_GRAY8(ocean_mask, "ocean-mask.png");
  WS_WRITE_GRAY8(biome_id, "biome-id.png");
  WS_WRITE_GRAY8(ecosystem_id, "ecosystem-id.png");
  WS_WRITE_GRAY8(material_id, "material-id.png");
  WS_WRITE_GRAY8(feature_flags, "feature-flags.png");
  WS_WRITE_GRAY8(drainage_direction, "drainage-direction.png");
  WS_WRITE_GRAY8(stream_order, "stream-order.png");
  WS_WRITE_GRAY8(river_class, "river-class.png");
  WS_WRITE_GRAY8(lake_mask, "lake-mask.png");
#undef WS_WRITE_GRAY8
  write_watershed_ids(directory / "watershed-ids.u32le", maps.watershed_id);

  std::ofstream manifest(directory / "maps.json",
                         std::ios::binary | std::ios::trunc);
  if (!manifest) {
    throw std::runtime_error("could not create world maps manifest");
  }
  manifest << maps_manifest_text(maps, width, depth, settings, seed);
  manifest.flush();
  if (!manifest) {
    throw std::runtime_error("could not finish writing world maps manifest");
  }
}

}  // namespace

[[nodiscard]] std::string metadata_text(std::uint64_t seed) {
  std::ostringstream text;
  text
      << "# RGBA terrain data map v2\n"
      "format_version=2\n"
      "channel.r=height16_msb\n"
      "channel.g=height16_lsb\n"
      "channel.b=material_feature_flags\n"
      "channel.a=biome_id\n"
      "min_height=" << terrain_world_profile::kMinimumHeight << "\n"
      "max_height=" << terrain_world_profile::kMaximumHeight << "\n"
      "volume_height=" << terrain_world_profile::kVolumeHeight << "\n"
      "sea_level=" << terrain_world_profile::kSeaLevel << "\n"
      "subsurface_depth=4\n"
      "water_threshold=128\n"
      "default_material=1\n"
      "subsurface_material=2\n"
      "deep_material=3\n"
      "water_material=6\n"
      "default_biome=0\n"
      "solid_density=255\n"
      << "world_seed=" << seed << "\n"
      << "plan_width=" << terrain_world_profile::kProductionWidth << "\n"
      << "plan_depth=" << terrain_world_profile::kProductionDepth << "\n"
      << "region_origin_x=" << terrain_world_profile::kPreviewOriginX << "\n"
      << "region_origin_z=" << terrain_world_profile::kPreviewOriginZ << "\n"
      << "generator_id=" << terrain_world_profile::kGeneratorIdentity << "\n"
      << "generator_version=" << terrain_world_profile::kTerrainMapGeneratorVersion << "\n"
      << "content_version=" << terrain_world_profile::kContentVersion << "\n";
  return text.str();
}

MapFiles generated_map_files() {
  const auto directory =
      std::filesystem::path("worlds") / "generated-world";
  return {directory / "terrain.png", directory / "terrain.rgba-terrain",
          directory / "terrain.channels.png", directory / "terrain.rgb.png",
          directory / "diagnostics", directory / "maps"};
}

void generate_png_map(const MapFiles& files, std::uint32_t seed) {
  const ws::rgba_terrain_core::WorldSampler sampler(
      terrain_world_profile::make_production_plan(seed));
  generate_png_map(files, sampler);
}

void generate_png_map(
    const MapFiles& files,
    const ws::rgba_terrain_core::WorldSampler& sampler) {
  if (files.png.empty() || files.metadata.empty()) {
    throw std::invalid_argument("terrain output paths must not be empty");
  }
  if (sampler.plan().width != terrain_world_profile::kProductionWidth ||
      sampler.plan().depth != terrain_world_profile::kProductionDepth) {
    throw std::invalid_argument("preview requires the production world plan");
  }

  // The optional preview is a centered bounded window of the exact same plan
  // used by direct production streaming. Normal Play never calls this path.
  const auto width = static_cast<std::size_t>(kSeedSizeX);
  const auto depth = static_cast<std::size_t>(kSeedSizeZ);
  const auto settings = terrain_world_profile::settings();
  ws::rgba_terrain_core::WorldClimateDiagnosticImages climate_diagnostics;
  ws::rgba_terrain_core::WorldHydrologyDiagnosticImages hydrology_diagnostics;
  ws::rgba_terrain_core::WorldDataMapImages data_maps;
  const auto image = sampler.generate_rgba_region(
      terrain_world_profile::kPreviewOriginX,
      terrain_world_profile::kPreviewOriginZ, width, depth, settings,
      &climate_diagnostics, &hydrology_diagnostics, &data_maps);
  const auto bytes = flatten_rgba(image);

  if (!files.data_maps_directory.empty()) {
    write_world_data_maps(files.data_maps_directory, data_maps,
                          width, depth, settings, sampler.plan().seed);
  }

  if (!files.diagnostics_directory.empty()) {
    std::filesystem::create_directories(files.diagnostics_directory);
    write_diagnostic_png(files.diagnostics_directory / "temperature.png",
                         climate_diagnostics.temperature);
    write_diagnostic_png(files.diagnostics_directory / "humidity.png",
                         climate_diagnostics.humidity);
    write_diagnostic_png(files.diagnostics_directory / "precipitation.png",
                         climate_diagnostics.precipitation);
    write_diagnostic_png(files.diagnostics_directory / "orographic-lift.png",
                         climate_diagnostics.orographic_lift);
    write_diagnostic_png(files.diagnostics_directory / "rain-shadow.png",
                         climate_diagnostics.rain_shadow);
    write_diagnostic_png(files.diagnostics_directory / "ocean-moisture.png",
                         climate_diagnostics.ocean_moisture);
    write_diagnostic_png(files.diagnostics_directory / "flow-accumulation.png",
                         hydrology_diagnostics.flow_accumulation);
    write_diagnostic_png(files.diagnostics_directory / "river-strength.png",
                         hydrology_diagnostics.river_strength);
    write_diagnostic_png(files.diagnostics_directory / "drainage-direction.png",
                         hydrology_diagnostics.drainage_direction);
    write_diagnostic_png(files.diagnostics_directory / "lake-depth.png",
                         hydrology_diagnostics.lake_depth);
    write_diagnostic_png(files.diagnostics_directory / "lake-basins.png",
                         hydrology_diagnostics.lake_basins);
    write_diagnostic_png(files.diagnostics_directory / "stream-order.png",
                         hydrology_diagnostics.stream_order);
    write_diagnostic_png(files.diagnostics_directory / "river-class.png",
                         hydrology_diagnostics.river_class);
    write_diagnostic_png(files.diagnostics_directory / "watershed-basins.png",
                         hydrology_diagnostics.watershed_basins);
    write_diagnostic_png(files.diagnostics_directory / "river-influence.png",
                         hydrology_diagnostics.river_influence);
    write_diagnostic_png(files.diagnostics_directory / "mountain-peak-distance.png",
                         hydrology_diagnostics.mountain_peak_distance);
    write_diagnostic_png(files.diagnostics_directory / "hydraulic-erosion-delta.png",
                         hydrology_diagnostics.hydraulic_erosion_delta);
    write_diagnostic_png(files.diagnostics_directory / "thermal-erosion-delta.png",
                         hydrology_diagnostics.thermal_erosion_delta);
    write_diagnostic_png(files.diagnostics_directory / "fluvial-terrain-delta.png",
                         hydrology_diagnostics.fluvial_terrain_delta);
    write_diagnostic_png(files.diagnostics_directory / "erosion-delta.png",
                         hydrology_diagnostics.erosion_delta);
  }

  std::filesystem::create_directories(files.png.parent_path());
  const auto png_status = ws::image::write_rgba8_png_file(
      files.png.string(), static_cast<std::uint32_t>(width),
      static_cast<std::uint32_t>(depth), bytes);
  if (!png_status) {
    throw std::runtime_error(
        "could not write generated terrain PNG: " +
        png_status.error().message);
  }

  std::filesystem::create_directories(files.metadata.parent_path());
  std::ofstream sidecar(files.metadata, std::ios::binary | std::ios::trunc);
  if (!sidecar) {
    throw std::runtime_error("could not create terrain metadata sidecar");
  }
  sidecar << metadata_text(sampler.plan().seed);
  sidecar.flush();
  if (!sidecar) {
    throw std::runtime_error("could not finish writing terrain metadata sidecar");
  }
}

void generate_channel_preview_png(const MapFiles& files) {
  if (files.png.empty() || files.channel_preview.empty()) {
    throw std::invalid_argument("terrain preview paths must not be empty");
  }

  const auto loaded = ws::image::load_rgba8_file(files.png.string());
  if (!loaded) {
    throw std::runtime_error("could not decode saved terrain PNG for preview: " +
                             loaded.error().message);
  }
  const auto& source = *loaded;
  if (source.width == 0 || source.height == 0 ||
      source.width > std::numeric_limits<std::uint32_t>::max() / 2u ||
      source.height > std::numeric_limits<std::uint32_t>::max() / 2u) {
    throw std::runtime_error("saved terrain PNG dimensions cannot be previewed");
  }

  // Each quadrant is one original byte channel, visualized as grayscale.
  // Alpha is deliberately made opaque in this display-only sheet so biome
  // IDs remain visible instead of being interpreted as transparency.
  const std::uint32_t width = source.width * 2u;
  const std::uint32_t height = source.height * 2u;
  std::vector<std::uint8_t> preview(
      static_cast<std::size_t>(width) * height * 4u, 255u);
  for (std::uint32_t y = 0; y < source.height; ++y) {
    for (std::uint32_t x = 0; x < source.width; ++x) {
      const std::size_t source_offset =
          (static_cast<std::size_t>(y) * source.width + x) * 4u;
      for (std::uint32_t channel = 0; channel < 4u; ++channel) {
        const std::uint32_t dst_x = x + (channel & 1u) * source.width;
        const std::uint32_t dst_y = y + (channel >> 1u) * source.height;
        const std::size_t dst_offset =
            (static_cast<std::size_t>(dst_y) * width + dst_x) * 4u;
        const std::uint8_t value = source.pixels[source_offset + channel];
        preview[dst_offset + 0u] = value;
        preview[dst_offset + 1u] = value;
        preview[dst_offset + 2u] = value;
        preview[dst_offset + 3u] = 255u;
      }
    }
  }

  std::filesystem::create_directories(files.channel_preview.parent_path());
  const auto written = ws::image::write_rgba8_png_file(
      files.channel_preview.string(), width, height, preview);
  if (!written) {
    throw std::runtime_error("could not write terrain channel preview: " +
                             written.error().message);
  }
}

void generate_combined_rgb_preview_png(const MapFiles& files) {
  if (files.png.empty() || files.rgb_preview.empty()) {
    throw std::invalid_argument("terrain RGB preview paths must not be empty");
  }

  const auto loaded = ws::image::load_rgba8_file(files.png.string());
  if (!loaded) {
    throw std::runtime_error("could not decode saved terrain PNG for RGB preview: " +
                             loaded.error().message);
  }
  const auto& source = *loaded;
  if (source.width == 0 || source.height == 0) {
    throw std::runtime_error("saved terrain PNG has invalid dimensions");
  }

  // Direct channel composition: no palette, scaling, normalization or
  // reinterpretation. Alpha is opaque only in this display derivative;
  // the original alpha byte (biome ID) remains in terrain.png and the RGBA view.
  std::vector<std::uint8_t> preview(source.pixels.size(), 255u);
  for (std::size_t i = 0; i < source.pixels.size(); i += 4u) {
    preview[i + 0u] = source.pixels[i + 0u];
    preview[i + 1u] = source.pixels[i + 1u];
    preview[i + 2u] = source.pixels[i + 2u];
    preview[i + 3u] = 255u;
  }

  std::filesystem::create_directories(files.rgb_preview.parent_path());
  const auto written = ws::image::write_rgba8_png_file(
      files.rgb_preview.string(), source.width, source.height, preview);
  if (!written) {
    throw std::runtime_error("could not write terrain RGB preview: " +
                             written.error().message);
  }
}

TerrainImportReport import_png_map(
    World& world, const MapFiles& files) {
  const auto metadata =
      ws::rgba_terrain_core::load_metadata(files.metadata.string());
  // The data-map's extent: the loader maps the RGBA/sampler region one
  // to one onto the seed region (kSeedChunksX*16 by kSeedChunksZ*16), so
  // no source column is lost to resampling. This is map policy, NOT a
  // world extent - the world itself has none (see world.hpp).
  const auto width = static_cast<std::size_t>(kSeedSizeX);
  const auto depth = static_cast<std::size_t>(kSeedSizeZ);

  // New worlds are reconstructed from the typed environmental maps. The
  // RGBA v2 PNG remains a compatibility fallback for older saved worlds.
  ws::rgba_terrain_core::VoxelVolume volume;
  const auto manifest = files.data_maps_directory / "maps.json";
  if (!files.data_maps_directory.empty() &&
      std::filesystem::exists(manifest)) {
    const auto maps = load_game_world_maps(files.data_maps_directory,
                                           width, depth);
    volume = ws::rgba_terrain_core::generate_voxel_volume(
        maps, metadata.settings);
  } else {
    const auto image =
        ws::rgba_terrain_core::load_rgba_image(files.png.string());
    if (image.width != width || image.height != depth) {
      throw std::runtime_error(
          "saved terrain PNG must be exactly 256x256 for this game build");
    }
    volume = ws::rgba_terrain_core::generate_voxel_volume(
        image, metadata.layout, metadata.settings);
  }
  const auto imported = import_terrain_volume(world, volume);
  if (!imported) {
    throw std::runtime_error(imported.error().message);
  }
  return *imported;
}

}  // namespace voxel::terrain_world_io
