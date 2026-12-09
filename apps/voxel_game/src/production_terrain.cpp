#include "production_terrain.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <exception>
#include <string>
#include <utility>

#include <ws/jobs/errors.hpp>
#include <ws/math/noise.hpp>

#include "terrain_mapping.hpp"

namespace voxel {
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

[[nodiscard]] ws::core::Result<SampledField> sample_field(
    const ws::rgba_terrain_core::WorldSampler& sampler,
    const ws::rgba_terrain_core::TerrainSettings& settings,
    const ws::rgba_terrain_core::ChannelLayout& layout,
    ws::world::ChunkCoord address, const ws::jobs::CancelToken& cancel) {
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
      y < rule.minimum_surface_y || y > rule.maximum_surface_y ||
      y + rule.vertical_radius >= kWorldHeight ||
      anchor->water_y > anchor->surface_y ||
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
    ws::world::ChunkCoord address, const ws::jobs::CancelToken& cancel) {
  if (cancel.cancelled()) return ws::jobs::fail(ws::jobs::JobError::cancelled);
  if (!production_plan_contains(address)) {
    return terrain_error(ProductionTerrainError::outside_plan,
                         "chunk lies outside the finite production plan");
  }
  auto field = sample_field(sampler, settings, layout, address, cancel);
  if (!field) return ws::core::unexpected<ws::core::Error>(field.error());

  GenerationContext context{Chunk(address), std::move(*field)};
  context.chunk.generator_version = terrain_world_profile::kGeneratorVersion;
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

ProductionTerrainGenerator::ProductionTerrainGenerator(
    std::shared_ptr<const ws::rgba_terrain_core::WorldSampler> sampler,
    ws::rgba_terrain_core::TerrainSettings settings,
    ws::rgba_terrain_core::ChannelLayout layout)
    : sampler_(std::move(sampler)),
      settings_(std::move(settings)),
      layout_(std::move(layout)) {}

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
    auto prepared = prepare_generation(*sampler_, settings_, layout_, address,
                                       cancel);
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
    auto prepared = prepare_generation(*sampler_, settings_, layout_, address,
                                       cancel);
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

}  // namespace voxel
