#include "production_terrain.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <exception>
#include <list>
#include <limits>
#include <mutex>
#include <string>
#include <stdexcept>
#include <utility>

#include <ws/jobs/errors.hpp>
#include <ws/math/noise.hpp>

#include "terrain_mapping.hpp"

namespace voxel {
namespace {

class IslandSamplerCache {
 public:
  [[nodiscard]] std::shared_ptr<const ws::rgba_terrain_core::WorldSampler>
  acquire(const IslandDescriptor& island) {
    std::lock_guard lock(mutex_);
    const auto found = std::find_if(
        entries_.begin(), entries_.end(), [&](const Entry& entry) {
          return entry.cell_x == island.cell_x &&
                 entry.cell_z == island.cell_z &&
                 entry.seed == island.seed;
        });
    if (found != entries_.end()) {
      entries_.splice(entries_.begin(), entries_, found);
      return entries_.front().sampler;
    }

    auto plan = terrain_world_profile::make_world_plan(
        IslandLayout::kIslandSize, IslandLayout::kIslandSize, island.seed);
    // make_world_plan validates the settings and WorldSampler validates its
    // owned copy. Avoid a third validation on every cold island miss.
    // The app adds its guaranteed landing shelf to sampled maps after
    // generation. Keep WorldSampler's climate/hydrology plan unmodified.
    auto sampler =
        std::make_shared<const ws::rgba_terrain_core::WorldSampler>(
            std::move(plan));
    entries_.push_front(
        Entry{island.cell_x, island.cell_z, island.seed, sampler});
    // WorldSampler owns immutable, potentially sizeable hydrology grids.
    // Keep only the two most recently requested islands resident in the cache.
    while (entries_.size() > 2u) entries_.pop_back();
    return sampler;
  }

 private:
  struct Entry {
    std::int64_t cell_x = 0;
    std::int64_t cell_z = 0;
    std::uint64_t seed = 0;
    std::shared_ptr<const ws::rgba_terrain_core::WorldSampler> sampler;
  };

  std::mutex mutex_;
  std::list<Entry> entries_;
};

}  // namespace

struct ProductionIslandWorldState {
  explicit ProductionIslandWorldState(std::uint64_t seed) : layout(seed) {}
  IslandLayout layout;
  IslandSamplerCache cache;
};

namespace {

enum class ProductionTerrainError : std::int32_t {
  outside_plan = 1,
  invalid_sampler = 2,
  sampling_failed = 3,
  invalid_volume = 4,
  unsupported_material = 5,
  unsupported_density = 6,
  unsupported_biome = 7,
  inconsistent_column = 8,
};

[[nodiscard]] ws::core::unexpected<ws::core::Error> terrain_error(
    ProductionTerrainError code, std::string message) {
  return ws::core::fail(static_cast<std::int32_t>(code),
                        "voxel.production_terrain", std::move(message));
}

struct SampledColumn {
  int surface_y = -1;
  int water_y = -1;
  Block surface = Block::air;
  Biome biome = Biome::plains;
  std::uint8_t feature_flags = 0;
};

// One immutable column cache serves every pass, including feature support.
// The dense sampler volume is validated and collapsed here instead of being
// rescanned or retained by each later pass. No column or voxel allocates.
struct SampledField {
  int origin_x = 0;
  int origin_z = 0;
  int width = 0;
  int depth = 0;
  std::vector<SampledColumn> columns;

  [[nodiscard]] const SampledColumn* at(int x, int z) const noexcept {
    const int local_x = x - origin_x;
    const int local_z = z - origin_z;
    if (local_x < 0 || local_z < 0 || local_x >= width || local_z >= depth) {
      return nullptr;
    }
    return &columns[static_cast<std::size_t>(local_x) +
                    static_cast<std::size_t>(local_z) *
                        static_cast<std::size_t>(width)];
  }
};

struct GenerationContext {
  Chunk chunk;
  SampledField field;
  Block deep_material = Block::stone;
  Block subsurface_material = Block::dirt;
  std::uint32_t subsurface_depth = 4;
  std::uint32_t seed = 0;
};

[[nodiscard]] std::uint32_t generation_seed(
    const ws::rgba_terrain_core::WorldSampler& sampler) noexcept {
  const std::uint64_t seed = sampler.plan().seed;
  return static_cast<std::uint32_t>(seed) ^
         static_cast<std::uint32_t>(seed >> 32u) * 0x9E3779B9u;
}

[[nodiscard]] bool pass_enabled(ProductionPass final_pass,
                                ProductionPass pass) noexcept {
  return static_cast<std::uint8_t>(pass) <=
         static_cast<std::uint8_t>(final_pass);

}

[[nodiscard]] std::uint16_t encode_height(
    double height, const ws::rgba_terrain_core::TerrainSettings& settings);

// A deterministic spawn shelf guarantees dry, solid terrain at the starting
// island's center even when the island's natural sampler classifies that area
// as ocean (ocean samples intentionally bypass WorldRegion influences).
void apply_landing_shelf(
    ws::rgba_terrain_core::WorldDataMapImages& maps,
    std::int64_t local_origin_x, std::int64_t local_origin_z,
    const ws::rgba_terrain_core::TerrainSettings& settings) {
  constexpr double kCoreRadius = 128.0;
  constexpr double kOuterRadius = 512.0;
  constexpr double kCoreHeight = 32.0;
  constexpr double kRadiusSquared = kOuterRadius * kOuterRadius;
  const double span = static_cast<double>(settings.max_height) -
                      static_cast<double>(settings.min_height);
  const double sea_level = static_cast<double>(settings.sea_level);

  for (std::size_t z = 0; z < maps.elevation.height; ++z) {
    for (std::size_t x = 0; x < maps.elevation.width; ++x) {
      const std::int64_t local_x =
          local_origin_x + static_cast<std::int64_t>(x);
      const std::int64_t local_z =
          local_origin_z + static_cast<std::int64_t>(z);
      const double dx = static_cast<double>(
          local_x - IslandLayout::kIslandSize / 2);
      const double dz = static_cast<double>(
          local_z - IslandLayout::kIslandSize / 2);
      const double radius_squared = dx * dx + dz * dz;
      if (radius_squared > kRadiusSquared) continue;

      const double radius = std::sqrt(radius_squared);
      const double t = std::clamp(
          (radius - kCoreRadius) / (kOuterRadius - kCoreRadius), 0.0, 1.0);
      const double smooth = t * t * (3.0 - 2.0 * t);
      const double shelf_height = kCoreHeight - (kCoreHeight - sea_level) * smooth;
      const std::size_t index = z * maps.elevation.width + x;
      const double old_height = static_cast<double>(settings.min_height) +
          static_cast<double>(maps.elevation.pixels[index]) / 65535.0 * span;
      // The shelf is a minimum-height guarantee, not a blanket biome or
      // hydrology override. Preserve naturally higher columns byte-for-byte.
      if (old_height >= shelf_height) continue;

      const std::uint16_t encoded = encode_height(shelf_height, settings);
      maps.elevation.pixels[index] = encoded;
      maps.lake_bed_elevation.pixels[index] = encoded;
      maps.ocean_mask.pixels[index] = 0u;
      maps.lake_mask.pixels[index] = 0u;
      maps.lake_depth.pixels[index] = 0u;
      maps.flow_accumulation.pixels[index] = 0u;
      maps.river_strength.pixels[index] = 0u;
      maps.river_influence.pixels[index] = 0u;
      maps.stream_order.pixels[index] = 0u;
      maps.river_class.pixels[index] = 0u;
      maps.watershed_id.pixels[index] = 0u;
      maps.drainage_direction.pixels[index] = 255u;
      maps.feature_flags.pixels[index] = 0u;
      maps.biome_id.pixels[index] = 12u;
      maps.ecosystem_id.pixels[index] = 3u;
      maps.material_id.pixels[index] = 4u;
      maps.mountain_strength.pixels[index] = 0u;
    }
  }
}

[[nodiscard]] ws::core::Result<SampledField> sample_archipelago_field(
    ProductionIslandWorldState& world,
    const ws::rgba_terrain_core::TerrainSettings& settings,
    ws::world::ChunkCoord address, const ws::jobs::CancelToken& cancel);

[[nodiscard]] ws::core::Result<SampledField> sample_field(
    const ws::rgba_terrain_core::WorldSampler& sampler,
    const ws::rgba_terrain_core::TerrainSettings& settings,
    const ws::rgba_terrain_core::ChannelLayout& layout,
    ws::world::ChunkCoord address, const ws::jobs::CancelToken& cancel,
    ProductionIslandWorldState* island_world = nullptr) {
  if (island_world != nullptr) {
    return sample_archipelago_field(*island_world, settings, address, cancel);
  }
  (void)layout;  // typed WorldDataMapImages use the sampler's fixed v2 layout
  using production_content::kFeatureHalo;
  constexpr std::int64_t plan_end_x =
      terrain_world_profile::kProductionOriginX +
      terrain_world_profile::kProductionWidth;
  constexpr std::int64_t plan_end_z =
      terrain_world_profile::kProductionOriginZ +
      terrain_world_profile::kProductionDepth;
  const int chunk_x = address.x * kChunkSizeX;
  const int chunk_z = address.z * kChunkSizeZ;

  // Clip only at the finite plan. Interior chunks always use the full derived
  // feature halo, so an artificial sampler-region edge never changes a cell.
  const auto first_x = std::max<std::int64_t>(
      static_cast<std::int64_t>(chunk_x) - kFeatureHalo,
      terrain_world_profile::kProductionOriginX);
  const auto first_z = std::max<std::int64_t>(
      static_cast<std::int64_t>(chunk_z) - kFeatureHalo,
      terrain_world_profile::kProductionOriginZ);
  const auto last_x = std::min<std::int64_t>(
      static_cast<std::int64_t>(chunk_x) + kChunkSizeX + kFeatureHalo,
      plan_end_x);
  const auto last_z = std::min<std::int64_t>(
      static_cast<std::int64_t>(chunk_z) + kChunkSizeZ + kFeatureHalo,
      plan_end_z);

  SampledField result;
  result.origin_x = static_cast<int>(first_x);
  result.origin_z = static_cast<int>(first_z);
  result.width = static_cast<int>(last_x - first_x);
  result.depth = static_cast<int>(last_z - first_z);

  ws::rgba_terrain_core::WorldDataMapImages maps;
  (void)sampler.generate_rgba_region(
      terrain_world_profile::plan_x(first_x),
      terrain_world_profile::plan_z(first_z),
      static_cast<std::size_t>(result.width),
      static_cast<std::size_t>(result.depth), settings, nullptr, nullptr,
      &maps);
  if (cancel.cancelled()) return ws::jobs::fail(ws::jobs::JobError::cancelled);

  const auto volume = ws::rgba_terrain_core::generate_voxel_volume(
      maps, settings);
  if (volume.width != static_cast<std::size_t>(result.width) ||
      volume.depth != static_cast<std::size_t>(result.depth) ||
      volume.height != static_cast<std::size_t>(kWorldHeight)) {
    return terrain_error(ProductionTerrainError::invalid_volume,
                         "sampler produced unexpected chunk-halo dimensions");
  }
  volume.validate();
  result.columns.resize(volume.width * volume.depth);

  for (std::size_t z = 0; z < volume.depth; ++z) {
    if (cancel.cancelled()) {
      return ws::jobs::fail(ws::jobs::JobError::cancelled);
    }
    for (std::size_t x = 0; x < volume.width; ++x) {
      const auto& first = volume.at(x, 0, z);
      SampledColumn column;
      if (!terrain_mapping::map_biome(first.biome_id, column.biome)) {
        return terrain_error(
            ProductionTerrainError::unsupported_biome,
            "unsupported biome ID " + std::to_string(first.biome_id));
      }
      column.feature_flags = first.feature_flags;
      for (std::size_t y = 0; y < volume.height; ++y) {
        const auto& voxel = volume.at(x, y, z);
        if (voxel.biome_id != first.biome_id ||
            voxel.feature_flags != first.feature_flags) {
          return terrain_error(
              ProductionTerrainError::inconsistent_column,
              "column biome/feature metadata is inconsistent");
        }
        if (!terrain_mapping::supported_density(voxel)) {
          return terrain_error(
              ProductionTerrainError::unsupported_density,
              "game blocks require full or empty density");
        }
        Block block = Block::air;
        if (!terrain_mapping::map_voxel(voxel, block)) {
          return terrain_error(
              voxel.kind == ws::rgba_terrain_core::VoxelKind::Solid
                  ? ProductionTerrainError::unsupported_material
                  : ProductionTerrainError::invalid_volume,
              voxel.kind == ws::rgba_terrain_core::VoxelKind::Solid
                  ? "unsupported solid material ID " +
                        std::to_string(voxel.material_id)
                  : "unsupported voxel kind");
        }
        if (voxel.kind == ws::rgba_terrain_core::VoxelKind::Solid) {
          column.surface_y = static_cast<int>(y);
          column.surface = block;
        } else if (voxel.kind == ws::rgba_terrain_core::VoxelKind::Water) {
          column.water_y = static_cast<int>(y);
        }
      }
      if (column.surface_y < 0) {
        return terrain_error(ProductionTerrainError::invalid_volume,
                             "production column has no supporting terrain");
      }
      result.columns[x + z * volume.width] = column;
    }
  }
  return ws::core::Result<SampledField>{std::move(result)};
}


[[nodiscard]] ws::core::Result<SampledColumn> collapse_column(
    const ws::rgba_terrain_core::VoxelVolume& volume,
    std::size_t x, std::size_t z) {
  const auto& first = volume.at(x, 0, z);
  SampledColumn column;
  if (!terrain_mapping::map_biome(first.biome_id, column.biome)) {
    return terrain_error(
        ProductionTerrainError::unsupported_biome,
        "unsupported biome ID " + std::to_string(first.biome_id));
  }
  column.feature_flags = first.feature_flags;
  for (std::size_t y = 0; y < volume.height; ++y) {
    const auto& voxel = volume.at(x, y, z);
    if (voxel.biome_id != first.biome_id ||
        voxel.feature_flags != first.feature_flags) {
      return terrain_error(
          ProductionTerrainError::inconsistent_column,
          "column biome/feature metadata is inconsistent");
    }
    if (!terrain_mapping::supported_density(voxel)) {
      return terrain_error(
          ProductionTerrainError::unsupported_density,
          "game blocks require full or empty density");
    }
    Block block = Block::air;
    if (!terrain_mapping::map_voxel(voxel, block)) {
      return terrain_error(
          voxel.kind == ws::rgba_terrain_core::VoxelKind::Solid
              ? ProductionTerrainError::unsupported_material
              : ProductionTerrainError::invalid_volume,
          voxel.kind == ws::rgba_terrain_core::VoxelKind::Solid
              ? "unsupported solid material ID " +
                    std::to_string(voxel.material_id)
              : "unsupported voxel kind");
    }
    if (voxel.kind == ws::rgba_terrain_core::VoxelKind::Solid) {
      column.surface_y = static_cast<int>(y);
      column.surface = block;
    } else if (voxel.kind == ws::rgba_terrain_core::VoxelKind::Water) {
      column.water_y = static_cast<int>(y);
    }
  }
  if (column.surface_y < 0) {
    return terrain_error(ProductionTerrainError::invalid_volume,
                         "production column has no supporting terrain");
  }
  return ws::core::Result<SampledColumn>{column};
}

[[nodiscard]] std::uint16_t encode_height(
    double height, const ws::rgba_terrain_core::TerrainSettings& settings) {
  const double span = static_cast<double>(settings.max_height) -
                      static_cast<double>(settings.min_height);
  const double normalized = std::clamp(
      (height - static_cast<double>(settings.min_height)) / span, 0.0, 1.0);
  return static_cast<std::uint16_t>(
      std::floor(normalized * 65535.0 + 0.5));
}

// Each isolated plan gets an authored coast: a guaranteed ocean rim and a
// 384-block height-limited ramp. This removes abrupt cut edges without
// modifying the authoritative inland erosion or drainage solution.
void apply_island_coast(
    ws::rgba_terrain_core::WorldDataMapImages& maps,
    std::int64_t local_origin_x, std::int64_t local_origin_z,
    const ws::rgba_terrain_core::TerrainSettings& settings) {
  const double sea_level = static_cast<double>(settings.sea_level);
  constexpr double kOceanFloor = 4.0;
  constexpr std::int64_t kCoastEnd =
      IslandLayout::kForcedOceanRim + IslandLayout::kCoastalRamp;
  for (std::size_t z = 0; z < maps.elevation.height; ++z) {
    for (std::size_t x = 0; x < maps.elevation.width; ++x) {
      const std::int64_t local_x =
          local_origin_x + static_cast<std::int64_t>(x);
      const std::int64_t local_z =
          local_origin_z + static_cast<std::int64_t>(z);
      const std::int64_t edge_distance = std::min({
          local_x, local_z,
          IslandLayout::kIslandSize - 1 - local_x,
          IslandLayout::kIslandSize - 1 - local_z});
      if (edge_distance >= kCoastEnd) continue;

      const std::size_t index = z * maps.elevation.width + x;
      const double old_normalized =
          static_cast<double>(maps.elevation.pixels[index]) / 65535.0;
      const double span = static_cast<double>(settings.max_height) -
                          static_cast<double>(settings.min_height);
      const double old_height =
          static_cast<double>(settings.min_height) + old_normalized * span;
      const double ramp = std::clamp(
          static_cast<double>(edge_distance -
                              IslandLayout::kForcedOceanRim) /
              static_cast<double>(IslandLayout::kCoastalRamp),
          0.0, 1.0);
      double height = edge_distance <= IslandLayout::kForcedOceanRim
          ? kOceanFloor
          : std::min(old_height,
                     kOceanFloor +
                         (static_cast<double>(settings.max_height) -
                          kOceanFloor) * ramp);
      bool ocean = maps.ocean_mask.pixels[index] != 0u ||
                   edge_distance <= IslandLayout::kForcedOceanRim ||
                   height <= sea_level;
      if (ocean) height = std::min(height, sea_level - 1.0);

      const std::uint16_t encoded = encode_height(height, settings);
      maps.elevation.pixels[index] = encoded;
      maps.lake_bed_elevation.pixels[index] = encoded;
      maps.ocean_mask.pixels[index] = ocean ? 255u : 0u;
      // Beaches use one stable sandy surface and do not carry inland forest,
      // mountain, river or lake metadata into the forced coastal transition.
      maps.biome_id.pixels[index] = 0u;
      maps.ecosystem_id.pixels[index] = 0u;
      maps.material_id.pixels[index] = 4u;
      maps.feature_flags.pixels[index] = 0u;
      maps.mountain_strength.pixels[index] = 0u;
      maps.lake_mask.pixels[index] = 0u;
      maps.lake_depth.pixels[index] = 0u;
      maps.flow_accumulation.pixels[index] = 0u;
      maps.river_strength.pixels[index] = 0u;
      maps.river_influence.pixels[index] = 0u;
      maps.stream_order.pixels[index] = 0u;
      maps.river_class.pixels[index] = 0u;
      maps.watershed_id.pixels[index] = 0u;
      maps.drainage_direction.pixels[index] = 255u;
    }
  }
}

[[nodiscard]] ws::core::Result<SampledField> sample_archipelago_field(
    ProductionIslandWorldState& world,
    const ws::rgba_terrain_core::TerrainSettings& settings,
    ws::world::ChunkCoord address, const ws::jobs::CancelToken& cancel) {
  using production_content::kFeatureHalo;
  const std::int64_t chunk_x =
      static_cast<std::int64_t>(address.x) * kChunkSizeX;
  const std::int64_t chunk_z =
      static_cast<std::int64_t>(address.z) * kChunkSizeZ;
  const std::int64_t first_x = chunk_x - kFeatureHalo;
  const std::int64_t first_z = chunk_z - kFeatureHalo;
  const std::int64_t last_x = chunk_x + kChunkSizeX + kFeatureHalo;
  const std::int64_t last_z = chunk_z + kChunkSizeZ + kFeatureHalo;

  SampledField result;
  result.origin_x = static_cast<int>(first_x);
  result.origin_z = static_cast<int>(first_z);
  result.width = static_cast<int>(last_x - first_x);
  result.depth = static_cast<int>(last_z - first_z);
  const SampledColumn ocean{
      4, static_cast<int>(settings.sea_level), Block::sand,
      Biome::plains, 0u};
  result.columns.assign(
      static_cast<std::size_t>(result.width) *
          static_cast<std::size_t>(result.depth),
      ocean);

  const auto islands = world.layout.intersecting(
      first_x, first_z, last_x, last_z);
  if (islands.overflow) {
    return terrain_error(ProductionTerrainError::sampling_failed,
                         "chunk halo exceeds the bounded island-intersection query");
  }
  if (islands.empty()) {
    // Open ocean is analytic: no WorldSampler, hydrology grid, or allocation
    // proportional to world size is needed for an empty lattice cell.
    return ws::core::Result<SampledField>{std::move(result)};
  }
  if (islands.size() != 1u) {
    return terrain_error(
        ProductionTerrainError::sampling_failed,
        "one chunk halo intersected more than one archipelago island");
  }
  if (cancel.cancelled()) return ws::jobs::fail(ws::jobs::JobError::cancelled);

  const IslandDescriptor& island = islands.front();
  const std::int64_t sample_x = std::max(first_x, island.origin_x);
  const std::int64_t sample_z = std::max(first_z, island.origin_z);
  const std::int64_t sample_end_x = std::min(
      last_x, island.origin_x + IslandLayout::kIslandSize);
  const std::int64_t sample_end_z = std::min(
      last_z, island.origin_z + IslandLayout::kIslandSize);
  const std::size_t sample_width =
      static_cast<std::size_t>(sample_end_x - sample_x);
  const std::size_t sample_depth =
      static_cast<std::size_t>(sample_end_z - sample_z);

  const auto sampler = world.cache.acquire(island);
  ws::rgba_terrain_core::WorldDataMapImages maps;
  (void)sampler->generate_rgba_region(
      sample_x - island.origin_x, sample_z - island.origin_z,
      sample_width, sample_depth, settings, nullptr, nullptr, &maps);
  if (cancel.cancelled()) return ws::jobs::fail(ws::jobs::JobError::cancelled);

  apply_landing_shelf(maps, sample_x - island.origin_x,
                       sample_z - island.origin_z, settings);
  apply_island_coast(maps, sample_x - island.origin_x,
                     sample_z - island.origin_z, settings);
  const auto volume = ws::rgba_terrain_core::generate_voxel_volume(
      maps, settings);
  if (volume.width != sample_width || volume.depth != sample_depth ||
      volume.height != static_cast<std::size_t>(kWorldHeight)) {
    return terrain_error(ProductionTerrainError::invalid_volume,
                         "island sampler produced unexpected dimensions");
  }
  // generate_voxel_volume validates the owned volume before returning it;
  // avoid a second full voxel scan before collapsing it to sampled columns.

  const std::size_t destination_x =
      static_cast<std::size_t>(sample_x - first_x);
  const std::size_t destination_z =
      static_cast<std::size_t>(sample_z - first_z);
  for (std::size_t z = 0; z < sample_depth; ++z) {
    if (cancel.cancelled()) return ws::jobs::fail(ws::jobs::JobError::cancelled);
    for (std::size_t x = 0; x < sample_width; ++x) {
      auto column = collapse_column(volume, x, z);
      if (!column) {
        return ws::core::unexpected<ws::core::Error>(column.error());
      }
      result.columns[(destination_x + x) +
                     (destination_z + z) *
                         static_cast<std::size_t>(result.width)] = *column;
    }
  }
  return ws::core::Result<SampledField>{std::move(result)};
}

void sampled_terrain_pass(GenerationContext& context) {
  const int origin_x = context.chunk.coord.x * kChunkSizeX;
  const int origin_z = context.chunk.coord.z * kChunkSizeZ;
  for (int z = 0; z < kChunkSizeZ; ++z) {
    for (int x = 0; x < kChunkSizeX; ++x) {
      const SampledColumn* column = context.field.at(origin_x + x,
                                                     origin_z + z);
      assert(column != nullptr);
      context.chunk.columns[static_cast<std::size_t>(x) +
                            static_cast<std::size_t>(z) * kChunkSizeX] =
          ColumnMetadata{column->biome, column->feature_flags};
      for (int y = 0; y <= column->surface_y; ++y) {
        context.chunk.blocks[static_cast<std::size_t>(
            column_block_index(x, y, z))] = context.deep_material;
      }
    }
  }
}

void biome_surface_pass(GenerationContext& context) {
  const int origin_x = context.chunk.coord.x * kChunkSizeX;
  const int origin_z = context.chunk.coord.z * kChunkSizeZ;
  for (int z = 0; z < kChunkSizeZ; ++z) {
    for (int x = 0; x < kChunkSizeX; ++x) {
      const SampledColumn* column = context.field.at(origin_x + x,
                                                     origin_z + z);
      assert(column != nullptr);
      const int subsurface_y = std::max(
          0, column->surface_y - static_cast<int>(context.subsurface_depth));
      for (int y = subsurface_y; y < column->surface_y; ++y) {
        context.chunk.blocks[static_cast<std::size_t>(
            column_block_index(x, y, z))] = context.subsurface_material;
      }
      context.chunk.blocks[static_cast<std::size_t>(column_block_index(
          x, column->surface_y, z))] = column->surface;
    }
  }
}

void caves_pass(GenerationContext& context,
                const ws::jobs::CancelToken& cancel) {
  using ws::math::noise::value_noise3d;
  const int origin_x = context.chunk.coord.x * kChunkSizeX;
  const int origin_z = context.chunk.coord.z * kChunkSizeZ;
  for (int z = 0; z < kChunkSizeZ; ++z) {
    if (cancel.cancelled()) return;
    for (int x = 0; x < kChunkSizeX; ++x) {
      const SampledColumn* column = context.field.at(origin_x + x,
                                                     origin_z + z);
      assert(column != nullptr);
      const int maximum_y = column->surface_y -
                            static_cast<int>(context.subsurface_depth);
      for (int y = 3; y < maximum_y; ++y) {
        Block& block = context.chunk.blocks[static_cast<std::size_t>(
            column_block_index(x, y, z))];
        if (block != context.deep_material) continue;
        const int world_x = origin_x + x;
        const int world_z = origin_z + z;
        const float cave_a = value_noise3d(
            world_x * 0.075f, y * 0.075f, world_z * 0.075f,
            context.seed ^ 0xDEADBEEFu);
        const float cave_b = value_noise3d(
            world_x * 0.145f, y * 0.145f, world_z * 0.145f,
            context.seed ^ 0x8BADF00Du);
        if (cave_a > 0.64f && cave_b > 0.48f) block = Block::air;
      }
    }
  }
}

void ores_pass(GenerationContext& context,
               const ws::jobs::CancelToken& cancel) {
  using ws::math::noise::value_noise2d;
  using ws::math::noise::value_noise3d;
  const int origin_x = context.chunk.coord.x * kChunkSizeX;
  const int origin_z = context.chunk.coord.z * kChunkSizeZ;
  for (const production_content::OreRule& rule :
       production_content::kOreRules) {
    for (int z = 0; z < kChunkSizeZ; ++z) {
      if (cancel.cancelled()) return;
      for (int x = 0; x < kChunkSizeX; ++x) {
        for (int y = rule.minimum_y; y <= rule.maximum_y; ++y) {
          Block& block = context.chunk.blocks[static_cast<std::size_t>(
              column_block_index(x, y, z))];
          if (block != rule.host) continue;
          const int world_x = origin_x + x;
          const int world_z = origin_z + z;
          const float field = value_noise3d(
              world_x * rule.horizontal_scale, y * rule.vertical_scale,
              world_z * rule.horizontal_scale,
              context.seed ^ rule.seed_offset);
          if (field <= 1.0f - rule.scarcity) continue;
          if (rule.shape == production_content::OreShape::vein) {
            const float vein = value_noise2d(
                world_x * rule.horizontal_scale * 0.45f,
                world_z * rule.horizontal_scale * 0.45f,
                context.seed ^ rule.seed_offset ^ 0xA511E9B3u);
            if (vein <= 0.42f) continue;
          }
          block = rule.ore;
        }
      }
    }
  }
}

[[nodiscard]] bool supported_site(
    const SampledField& field,
    const production_content::DecorationRule& rule, int x, int y, int z) {
  const SampledColumn* anchor = field.at(x, z);
  if (anchor == nullptr || anchor->surface_y != y ||
      anchor->water_y > anchor->surface_y ||
      y < rule.minimum_surface_y || y > rule.maximum_surface_y ||
      y + rule.vertical_radius >= kWorldHeight ||
      !rule.supports(anchor->biome) || !rule.supports(anchor->surface)) {
    return false;
  }
  for (int dz = -rule.support_radius; dz <= rule.support_radius; ++dz) {
    for (int dx = -rule.support_radius; dx <= rule.support_radius; ++dx) {
      const SampledColumn* support = field.at(x + dx, z + dz);
      if (support == nullptr || support->surface_y != y ||
          support->water_y > support->surface_y ||
          !rule.supports(support->biome) ||
          !rule.supports(support->surface)) {
        return false;
      }
    }
  }
  return true;
}

[[nodiscard]] bool collect_feature_sites(
    const SampledField& field, ws::world::ChunkCoord address,
    std::uint32_t seed, const ws::jobs::CancelToken& cancel,
    std::vector<ProductionFeatureSite>& sites) {
  using ws::math::noise::hash01;
  const int origin_x = address.x * kChunkSizeX;
  const int origin_z = address.z * kChunkSizeZ;
  for (std::size_t rule_index = 0;
       rule_index < production_content::kDecorationRules.size();
       ++rule_index) {
    const auto& rule = production_content::kDecorationRules[rule_index];
    if (rule.placement != production_content::DecorationPlacement::region_column) {
      continue;
    }
    const int halo = rule.required_halo();
    const int first_region_x = ws::world::floor_div(
        origin_x - halo, rule.region_size);
    const int last_region_x = ws::world::floor_div(
        origin_x + kChunkSizeX - 1 + halo, rule.region_size);
    const int first_region_z = ws::world::floor_div(
        origin_z - halo, rule.region_size);
    const int last_region_z = ws::world::floor_div(
        origin_z + kChunkSizeZ - 1 + halo, rule.region_size);
    for (int region_z = first_region_z; region_z <= last_region_z;
         ++region_z) {
      if (cancel.cancelled()) return false;
      for (int region_x = first_region_x; region_x <= last_region_x;
           ++region_x) {
        const auto ux = static_cast<std::uint32_t>(region_x);
        const auto uz = static_cast<std::uint32_t>(region_z);
        if (hash01(ux * 3u, uz * 3u, seed ^ rule.seed_offset) >=
            rule.density) {
          continue;
        }
        const int local_x = static_cast<int>(hash01(
            ux ^ 0x68E31DA4u, uz, seed ^ rule.seed_offset ^ 0xB5297A4Du) *
            static_cast<float>(rule.region_size));
        const int local_z = static_cast<int>(hash01(
            uz ^ 0x1B56C4E9u, ux, seed ^ rule.seed_offset ^ 0x27182818u) *
            static_cast<float>(rule.region_size));
        const int x = region_x * rule.region_size + local_x;
        const int z = region_z * rule.region_size + local_z;
        if (x + rule.horizontal_radius < origin_x ||
            x - rule.horizontal_radius >= origin_x + kChunkSizeX ||
            z + rule.horizontal_radius < origin_z ||
            z - rule.horizontal_radius >= origin_z + kChunkSizeZ) {
          continue;
        }
        const SampledColumn* column = field.at(x, z);
        if (column == nullptr ||
            !supported_site(field, rule, x, column->surface_y, z)) {
          continue;
        }
        sites.push_back(ProductionFeatureSite{
            rule.kind, rule_index, x, column->surface_y, z});
      }
    }
  }
  std::sort(sites.begin(), sites.end(), [](const auto& a, const auto& b) {
    if (a.z != b.z) return a.z < b.z;
    if (a.x != b.x) return a.x < b.x;
    return a.rule_index < b.rule_index;
  });
  return !cancel.cancelled();
}

void write_feature(GenerationContext& context, int x, int y, int z,
                   Block block) {
  const int origin_x = context.chunk.coord.x * kChunkSizeX;
  const int origin_z = context.chunk.coord.z * kChunkSizeZ;
  if (x < origin_x || x >= origin_x + kChunkSizeX ||
      z < origin_z || z >= origin_z + kChunkSizeZ ||
      y < 0 || y >= kWorldHeight) {
    return;
  }
  Block& slot = context.chunk.blocks[static_cast<std::size_t>(
      column_block_index(x - origin_x, y, z - origin_z))];
  if (slot == Block::air) slot = block;
}

void primary_feature(GenerationContext& context,
                     const ProductionFeatureSite& site) {
  using production_content::DecorationKind;
  switch (site.kind) {
    case DecorationKind::tree:
      for (int y = site.y + 1; y <= site.y + 4; ++y) {
        write_feature(context, site.x, y, site.z, Block::wood);
      }
      return;
    case DecorationKind::ruin:
      for (int dz = -2; dz <= 2; ++dz) {
        for (int dx = -2; dx <= 2; ++dx) {
          write_feature(context, site.x + dx, site.y + 1, site.z + dz,
                        Block::cobblestone);
        }
      }
      for (const auto& corner : std::array<std::array<int, 2>, 4>{{
               {{-2, -2}}, {{2, -2}}, {{-2, 2}}, {{2, 2}}}}) {
        for (int dy = 2; dy <= 4; ++dy) {
          write_feature(context, site.x + corner[0], site.y + dy,
                        site.z + corner[1], Block::mossy_stone);
        }
      }
      return;
    case DecorationKind::village:
      for (int d = -5; d <= 5; ++d) {
        write_feature(context, site.x + d, site.y + 1, site.z,
                      Block::cobblestone);
        write_feature(context, site.x, site.y + 1, site.z + d,
                      Block::cobblestone);
      }
      for (const auto& center : std::array<std::array<int, 2>, 4>{{
               {{-3, -3}}, {{3, -3}}, {{-3, 3}}, {{3, 3}}}}) {
        for (int dz = -1; dz <= 1; ++dz) {
          for (int dx = -1; dx <= 1; ++dx) {
            write_feature(context, site.x + center[0] + dx, site.y + 1,
                          site.z + center[1] + dz, Block::planks);
          }
        }
        for (const auto& corner : std::array<std::array<int, 2>, 4>{{
                 {{-1, -1}}, {{1, -1}}, {{-1, 1}}, {{1, 1}}}}) {
          for (int dy = 2; dy <= 4; ++dy) {
            write_feature(context, site.x + center[0] + corner[0],
                          site.y + dy, site.z + center[1] + corner[1],
                          Block::wood);
          }
        }
      }
      return;
  }
}

void secondary_feature(GenerationContext& context,
                       const ProductionFeatureSite& site,
                       std::uint32_t seed) {
  using production_content::DecorationKind;
  switch (site.kind) {
    case DecorationKind::tree:
      for (int dy = 3; dy <= 5; ++dy) {
        const int radius = dy == 5 ? 1 : 2;
        for (int dz = -radius; dz <= radius; ++dz) {
          for (int dx = -radius; dx <= radius; ++dx) {
            if (dx == 0 && dz == 0 && dy <= 4) continue;
            write_feature(context, site.x + dx, site.y + dy, site.z + dz,
                          Block::leaves);
          }
        }
      }
      return;
    case DecorationKind::ruin:
      for (int d = -2; d <= 2; ++d) {
        for (int dy = 2; dy <= 3; ++dy) {
          if (ws::math::noise::hash01(
                  static_cast<std::uint32_t>(site.x + d),
                  static_cast<std::uint32_t>(site.z + dy),
                  seed ^ 0xC0FFEE11u) > 0.24f) {
            write_feature(context, site.x + d, site.y + dy, site.z - 2,
                          Block::mossy_stone);
            write_feature(context, site.x + d, site.y + dy, site.z + 2,
                          Block::cobblestone);
          }
        }
      }
      return;
    case DecorationKind::village:
      for (const auto& center : std::array<std::array<int, 2>, 4>{{
               {{-3, -3}}, {{3, -3}}, {{-3, 3}}, {{3, 3}}}}) {
        for (int dy = 2; dy <= 3; ++dy) {
          for (int d = -1; d <= 1; ++d) {
            write_feature(context, site.x + center[0] + d, site.y + dy,
                          site.z + center[1] - 1, Block::planks);
            write_feature(context, site.x + center[0] + d, site.y + dy,
                          site.z + center[1] + 1, Block::planks);
            write_feature(context, site.x + center[0] - 1, site.y + dy,
                          site.z + center[1] + d, Block::planks);
            write_feature(context, site.x + center[0] + 1, site.y + dy,
                          site.z + center[1] + d, Block::planks);
          }
        }
        for (int dz = -2; dz <= 2; ++dz) {
          for (int dx = -2; dx <= 2; ++dx) {
            write_feature(context, site.x + center[0] + dx, site.y + 5,
                          site.z + center[1] + dz, Block::planks);
          }
        }
        for (int dz = -1; dz <= 1; ++dz) {
          for (int dx = -1; dx <= 1; ++dx) {
            write_feature(context, site.x + center[0] + dx, site.y + 6,
                          site.z + center[1] + dz, Block::planks);
          }
        }
      }
      return;
  }
}

[[nodiscard]] bool decorations_pass(
    GenerationContext& context, const ws::jobs::CancelToken& cancel) {
  std::vector<ProductionFeatureSite> sites;
  if (!collect_feature_sites(context.field, context.chunk.coord, context.seed,
                             cancel, sites)) {
    return false;
  }
  // Two complete global-order sweeps are the collision rule: every trunk,
  // foundation and corner post exists before any crown, wall or roof writes.
  for (const ProductionFeatureSite& site : sites) {
    if (cancel.cancelled()) return false;
    primary_feature(context, site);
  }
  for (const ProductionFeatureSite& site : sites) {
    if (cancel.cancelled()) return false;
    secondary_feature(context, site, context.seed);
  }
  return !cancel.cancelled();
}

void fluid_fill_pass(GenerationContext& context,
                     const ws::jobs::CancelToken& cancel) {
  const int origin_x = context.chunk.coord.x * kChunkSizeX;
  const int origin_z = context.chunk.coord.z * kChunkSizeZ;
  for (int z = 0; z < kChunkSizeZ; ++z) {
    if (cancel.cancelled()) return;
    for (int x = 0; x < kChunkSizeX; ++x) {
      const SampledColumn* column = context.field.at(origin_x + x,
                                                     origin_z + z);
      assert(column != nullptr);
      for (int y = column->surface_y + 1; y <= column->water_y; ++y) {
        Block& block = context.chunk.blocks[static_cast<std::size_t>(
            column_block_index(x, y, z))];
        if (block == Block::air) block = Block::water;
      }
    }
  }
}

[[nodiscard]] ws::core::Result<GenerationContext> prepare_generation(
    const ws::rgba_terrain_core::WorldSampler& sampler,
    const ws::rgba_terrain_core::TerrainSettings& settings,
    const ws::rgba_terrain_core::ChannelLayout& layout,
    ws::world::ChunkCoord address, const ws::jobs::CancelToken& cancel,
    ProductionIslandWorldState* island_world, std::uint32_t generator_version) {
  if (cancel.cancelled()) return ws::jobs::fail(ws::jobs::JobError::cancelled);
  if (island_world == nullptr && !production_plan_contains(address)) {
    return terrain_error(ProductionTerrainError::outside_plan,
                         "chunk lies outside the finite production plan");
  }
  auto field = sample_field(sampler, settings, layout, address, cancel,
                            island_world);
  if (!field) return ws::core::unexpected<ws::core::Error>(field.error());

  GenerationContext context{Chunk(address), std::move(*field)};
  context.chunk.generator_version = generator_version;
  context.chunk.content_version = terrain_world_profile::kContentVersion;
  context.subsurface_depth = settings.subsurface_depth;
  context.seed = generation_seed(sampler);
  if (!terrain_mapping::map_solid_material(settings.deep_material,
                                           context.deep_material) ||
      !terrain_mapping::map_solid_material(
          settings.subsurface_material, context.subsurface_material)) {
    return terrain_error(ProductionTerrainError::unsupported_material,
                         "unsupported terrain layer material");
  }
  return ws::core::Result<GenerationContext>{std::move(context)};
}

}  // namespace

bool production_plan_contains(ws::world::ChunkCoord address) noexcept {
  const std::int64_t game_x =
      static_cast<std::int64_t>(address.x) * kChunkSizeX;
  const std::int64_t game_z =
      static_cast<std::int64_t>(address.z) * kChunkSizeZ;
  const std::int64_t x = terrain_world_profile::plan_x(game_x);
  const std::int64_t z = terrain_world_profile::plan_z(game_z);
  return x >= 0 && z >= 0 &&
         x + kChunkSizeX <= terrain_world_profile::kProductionWidth &&
         z + kChunkSizeZ <= terrain_world_profile::kProductionDepth;
}


bool ProductionTerrainGenerator::contains(
    ws::world::ChunkCoord address) const noexcept {
  if (island_world_ == nullptr) return production_plan_contains(address);
  using production_content::kFeatureHalo;
  const std::int64_t x =
      static_cast<std::int64_t>(address.x) * kChunkSizeX;
  const std::int64_t z =
      static_cast<std::int64_t>(address.z) * kChunkSizeZ;
  constexpr std::int64_t kMin =
      static_cast<std::int64_t>(std::numeric_limits<int>::min()) +
      kFeatureHalo;
  constexpr std::int64_t kMax =
      static_cast<std::int64_t>(std::numeric_limits<int>::max()) -
      kChunkSizeX - kFeatureHalo;
  return x >= kMin && z >= kMin && x <= kMax && z <= kMax;
}

ProductionTerrainGenerator::ProductionTerrainGenerator(
    std::shared_ptr<const ws::rgba_terrain_core::WorldSampler> sampler,
    ws::rgba_terrain_core::TerrainSettings settings,
    ws::rgba_terrain_core::ChannelLayout layout,
    std::uint32_t generator_version)
    : sampler_(std::move(sampler)),
      generator_version_(generator_version),
      settings_(std::move(settings)),
      layout_(std::move(layout)) {
  if (generator_version_ != terrain_world_profile::kLegacyGeneratorVersion &&
      generator_version_ != terrain_world_profile::kArchipelagoGeneratorVersion) {
    throw std::invalid_argument("unsupported production terrain generator version");
  }
  if (generator_version_ == terrain_world_profile::kArchipelagoGeneratorVersion &&
      sampler_) {
    island_world_ = std::make_shared<ProductionIslandWorldState>(
        sampler_->plan().seed);
  }
}

ws::core::Result<Chunk> ProductionTerrainGenerator::generate(
    ws::world::ChunkCoord address, const ws::jobs::CancelToken& cancel) const {
  return generate_to(address, ProductionPass::fluid_fill, cancel);
}

ws::core::Result<Chunk> ProductionTerrainGenerator::generate_to(
    ws::world::ChunkCoord address, ProductionPass final_pass,
    const ws::jobs::CancelToken& cancel) const {
  if (!sampler_) {
    return terrain_error(ProductionTerrainError::invalid_sampler,
                         "production terrain requires a world sampler");
  }
  try {
    if (!contains(address)) {
      return terrain_error(ProductionTerrainError::outside_plan,
                           "chunk address is outside the supported game-coordinate range");
    }
    auto prepared = prepare_generation(*sampler_, settings_, layout_, address,
                                       cancel, island_world_.get(),
                                       generator_version_);
    if (!prepared) {
      return ws::core::unexpected<ws::core::Error>(prepared.error());
    }
    GenerationContext context = std::move(*prepared);

    sampled_terrain_pass(context);
    if (pass_enabled(final_pass, ProductionPass::biome_surface)) {
      biome_surface_pass(context);
    }
    if (cancel.cancelled()) {
      return ws::jobs::fail(ws::jobs::JobError::cancelled);
    }
    if (pass_enabled(final_pass, ProductionPass::caves)) {
      caves_pass(context, cancel);
    }
    if (cancel.cancelled()) {
      return ws::jobs::fail(ws::jobs::JobError::cancelled);
    }
    if (pass_enabled(final_pass, ProductionPass::ores)) {
      ores_pass(context, cancel);
    }
    if (cancel.cancelled()) {
      return ws::jobs::fail(ws::jobs::JobError::cancelled);
    }
    if (pass_enabled(final_pass, ProductionPass::decorations) &&
        !decorations_pass(context, cancel)) {
      return ws::jobs::fail(ws::jobs::JobError::cancelled);
    }
    if (cancel.cancelled()) {
      return ws::jobs::fail(ws::jobs::JobError::cancelled);
    }
    if (pass_enabled(final_pass, ProductionPass::fluid_fill)) {
      fluid_fill_pass(context, cancel);
    }
    if (cancel.cancelled()) {
      return ws::jobs::fail(ws::jobs::JobError::cancelled);
    }
    context.chunk.state.lifecycle = ws::world::ChunkLifecycle::kGenerating;
    return ws::core::Result<Chunk>{std::move(context.chunk)};
  } catch (const std::exception& exception) {
    return terrain_error(ProductionTerrainError::sampling_failed,
                         exception.what());
  } catch (...) {
    return terrain_error(ProductionTerrainError::sampling_failed,
                         "unknown production terrain generation failure");
  }
}

ws::core::Result<std::vector<ProductionFeatureSite>>
ProductionTerrainGenerator::feature_sites(
    ws::world::ChunkCoord address, const ws::jobs::CancelToken& cancel) const {
  if (!sampler_) {
    return terrain_error(ProductionTerrainError::invalid_sampler,
                         "production terrain requires a world sampler");
  }
  try {
    if (!contains(address)) {
      return terrain_error(ProductionTerrainError::outside_plan,
                           "feature query is outside the supported game-coordinate range");
    }
    auto prepared = prepare_generation(*sampler_, settings_, layout_, address,
                                       cancel, island_world_.get(),
                                       generator_version_);
    if (!prepared) {
      return ws::core::unexpected<ws::core::Error>(prepared.error());
    }
    std::vector<ProductionFeatureSite> sites;
    if (!collect_feature_sites(prepared->field, address, prepared->seed, cancel,
                               sites)) {
      return ws::jobs::fail(ws::jobs::JobError::cancelled);
    }
    return ws::core::Result<std::vector<ProductionFeatureSite>>{
        std::move(sites)};
  } catch (const std::exception& exception) {
    return terrain_error(ProductionTerrainError::sampling_failed,
                         exception.what());
  } catch (...) {
    return terrain_error(ProductionTerrainError::sampling_failed,
                         "unknown production feature query failure");
  }
}

std::shared_ptr<const ws::rgba_terrain_core::WorldSampler>
make_production_sampler(std::uint32_t seed) {
  return std::make_shared<const ws::rgba_terrain_core::WorldSampler>(
      terrain_world_profile::make_production_plan(seed));
}

std::shared_ptr<const ws::rgba_terrain_core::WorldSampler>
make_archipelago_seed_sampler(std::uint32_t seed) {
  return std::make_shared<const ws::rgba_terrain_core::WorldSampler>(
      terrain_world_profile::make_world_plan(1, 1, seed));
}

}  // namespace voxel
