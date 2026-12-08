#pragma once

#include <ws/rgba_terrain_core/rgba_terrain.hpp>
#include <ws/rgba_terrain_core/world_plan.hpp>

#include <cstdint>
#include <memory>
#include <vector>

namespace ws::rgba_terrain_core {

// Optional climate-only preview layers. These images are diagnostic products;
// they never replace or alter the authoritative RGBA terrain map.
struct WorldClimateDiagnosticImages {
    RgbaImage temperature;
    RgbaImage humidity;
    RgbaImage precipitation;
    RgbaImage orographic_lift;
    RgbaImage rain_shadow;
    RgbaImage ocean_moisture;
};

// Optional hydrology preview layers. These are independent diagnostic images;
// they never replace or modify the authoritative RGBA terrain map.
struct WorldHydrologyDiagnosticImages {
    RgbaImage flow_accumulation;
    RgbaImage river_strength;
    RgbaImage drainage_direction;
    RgbaImage lake_depth;
    RgbaImage lake_basins;
    RgbaImage stream_order;
    RgbaImage river_class;
    RgbaImage watershed_basins;
    RgbaImage river_influence;
    RgbaImage mountain_peak_distance;
    // Red = incision, blue = deposition; intensity is normalized per world.
    RgbaImage erosion_delta;
    // Separate process diagnostics: hydraulic, thermal and fluvial terrain change.
    RgbaImage hydraulic_erosion_delta;
    RgbaImage thermal_erosion_delta;
    RgbaImage fluvial_terrain_delta;
};


struct WorldScalar16Map {
    std::size_t width = 0;
    std::size_t height = 0;
    std::vector<std::uint16_t> pixels;
};

struct WorldCategory8Map {
    std::size_t width = 0;
    std::size_t height = 0;
    std::vector<std::uint8_t> pixels;
};

struct WorldIdentifier32Map {
    std::size_t width = 0;
    std::size_t height = 0;
    std::vector<std::uint32_t> pixels;
};

// Lossless typed world fields, separate from visualization-oriented RGBA8
// diagnostics. Continuous fields are encoded as normalized 16-bit grayscale;
// categorical IDs remain exact 8-bit values. Watershed IDs remain uint32.
struct WorldDataMapImages {
    // Per-world decoding parameters for normalized continuous maps.
    double temperature_min_c = 0.0;
    double temperature_max_c = 1.0;
    double flow_accumulation_max = 0.0;
    bool flow_accumulation_log_encoded = true;
    double lake_depth_max_m = 0.0;
    double mountain_peak_distance_max_m = 0.0;
    double hydraulic_delta_max = 0.0;
    double thermal_delta_max = 0.0;
    double fluvial_delta_max = 0.0;

    // Continuous 16-bit maps. Encodings and physical ranges are described by
    // the generated maps.json manifest.
    WorldScalar16Map elevation;
    WorldScalar16Map lake_bed_elevation;
    WorldScalar16Map mountain_strength;
    WorldScalar16Map temperature;
    WorldScalar16Map humidity;
    WorldScalar16Map precipitation;
    WorldScalar16Map orographic_lift;
    WorldScalar16Map rain_shadow;
    WorldScalar16Map ocean_moisture;
    WorldScalar16Map flow_accumulation;
    WorldScalar16Map river_strength;
    WorldScalar16Map lake_depth;
    WorldScalar16Map river_influence;
    WorldScalar16Map mountain_peak_distance;
    WorldScalar16Map hydraulic_erosion_delta;
    WorldScalar16Map thermal_erosion_delta;
    WorldScalar16Map fluvial_terrain_delta;

    // Exact categorical fields; do not colorize these before game/tool use.
    WorldCategory8Map ocean_mask;
    WorldCategory8Map biome_id;
    WorldCategory8Map ecosystem_id;
    WorldCategory8Map material_id;
    WorldCategory8Map feature_flags;
    WorldCategory8Map drainage_direction;
    WorldCategory8Map stream_order;
    WorldCategory8Map river_class;
    WorldCategory8Map lake_mask;

    // Basin identity may exceed 8 bits. Stored as row-major uint32 values.
    WorldIdentifier32Map watershed_id;
};

// Construct a voxel volume directly from typed world maps. This is the
// production path for the voxel game; RGBA remains a compatibility export.
[[nodiscard]] VoxelVolume generate_voxel_volume(
    const WorldDataMapImages& maps, const TerrainSettings& settings);

// Hierarchical importance of a precipitation-fed river segment.
enum class RiverClass : std::uint8_t {
    None = 0,
    Stream = 1,     // Strahler order 1-2
    River = 2,      // Strahler order 3-4
    MajorRiver = 3, // Strahler order 5+
};

// D8 direction on the hydrology routing grid. North is negative world Z.
enum class DrainageDirection : std::uint8_t {
    North = 0,
    NorthEast = 1,
    East = 2,
    SouthEast = 3,
    South = 4,
    SouthWest = 5,
    West = 6,
    NorthWest = 7,
    Sink = 255,
};

struct WorldSample {
    double normalized_elevation = 0.0;
    double mountain_strength = 0.0;
    double elevation_m = 0.0;
    double continentalness = 0.0;
    double temperature_c = 0.0;
    // Normalized moisture-availability index in [0,1], not relative humidity.
    double humidity = 0.0;
    double precipitation = 0.0;

    // Climate diagnostics from the deterministic prevailing-wind fetch.
    double orographic_lift = 0.0;
    double rain_shadow = 0.0;
    double ocean_moisture = 0.0;

    // Hydrology diagnostics. Accumulation is precipitation-derived runoff,
    // including temperature-dependent rain and snowmelt, in source-cell
    // equivalents. Whole-world generation reports watershed IDs and Strahler
    // order; the bounded point-sample fallback reports only local stream
    // presence (order 1) and leaves watershed IDs zero.
    DrainageDirection drainage_direction = DrainageDirection::Sink;
    double watershed_accumulation = 0.0;
    double river_strength = 0.0;
    std::uint32_t watershed_id = 0;
    std::uint8_t stream_order = 0;
    RiverClass river_class = RiverClass::None;
    double lake_depth_m = 0.0;
    // Shared normalized spill elevation for cells classified inside a lake basin.
    double lake_surface_elevation = 0.0;

    std::uint8_t ecosystem_id = 0;
    std::uint8_t biome_id = 0;
    std::uint8_t material_id = 1;
    std::uint8_t feature_flags = 0;

    // Transition values near one indicate close competing candidates;
    // habitat_variation is a stable local field in [0,1].
    double ecosystem_transition = 0.0;
    double biome_transition = 0.0;
    double habitat_variation = 0.0;

    bool is_ocean = false;
    bool is_mountain = false;
    bool is_river = false;
    bool is_lake = false;

    friend bool operator==(const WorldSample&, const WorldSample&) = default;
};

// Authoritative deterministic 2D world generator. Production terrain maps
// should be generated through this sampler; generate_synthetic_map() is only
// a legacy v1 channel-layout adapter retained for source compatibility.
class WorldSampler {
public:
    // Owns a copy of the compact plan and validates it once at construction.
    explicit WorldSampler(WorldPlan plan);

    [[nodiscard]] const WorldPlan& plan() const noexcept { return plan_; }

    // Samples the analytical point field at one global X/Z coordinate.
    // This lightweight query uses bounded local hydrology; whole-world
    // erosion is applied by generate_rgba_region(), which has the finite
    // routing context needed to keep erosion continuous across chunks.
    // Coordinates outside the finite world are rejected.
    [[nodiscard]] WorldSample sample(
        std::int64_t world_x, std::int64_t world_z) const;

    // Produces an RGBA8 v2 terrain region plus optional visualization
    // diagnostics and exact typed data-map rasters at the same global origin.
    // Continuous typed maps are normalized uint16 fields, categorical maps
    // retain exact uint8 IDs/flags, and watershed identifiers are uint32.
    // The RGBA image remains the unchanged voxel-game import format. The
    // region must fit entirely inside the finite world.
    [[nodiscard]] RgbaImage generate_rgba_region(
        std::int64_t origin_x, std::int64_t origin_z,
        std::size_t width, std::size_t depth,
        const TerrainSettings& settings,
        WorldClimateDiagnosticImages* climate_diagnostics = nullptr,
        WorldHydrologyDiagnosticImages* hydrology_diagnostics = nullptr,
        WorldDataMapImages* data_maps = nullptr) const;

private:
    [[nodiscard]] WorldSample sample_impl(
        std::int64_t world_x, std::int64_t world_z,
        bool include_local_hydrology,
        double terrain_elevation_offset = 0.0) const;

    WorldPlan plan_;

    // Copies share the immutable whole-plan hydrology context. The cache is
    // implementation-only: region calls initialize it once and then only read.
    struct HydrologyCache;
    std::shared_ptr<HydrologyCache> hydrology_cache_;
};

}  // namespace ws::rgba_terrain_core
