#pragma once

#include <cstdint>
#include <memory>
#include <vector>

#include <ws/jobs/job_system.hpp>
#include <ws/rgba_terrain_core/world_sampler.hpp>
#include <ws/world/coords.hpp>

#include "production_content.hpp"
#include "terrain_world_profile.hpp"
#include "world.hpp"

namespace voxel {

// True only when all 16x16 columns of an address fit the finite production plan.
[[nodiscard]] bool production_plan_contains(
    ws::world::ChunkCoord address) noexcept;

enum class ProductionPass : std::uint8_t {
  sampled_terrain = 0,
  biome_surface,
  caves,
  ores,
  decorations,
  fluid_fill,
};

struct ProductionFeatureSite {
  production_content::DecorationKind kind =
      production_content::DecorationKind::tree;
  std::size_t rule_index = 0;
  int x = 0;
  int y = 0;
  int z = 0;

  friend bool operator==(const ProductionFeatureSite&,
                         const ProductionFeatureSite&) = default;
};

class ProductionTerrainGenerator {
 public:
  explicit ProductionTerrainGenerator(
      std::shared_ptr<const ws::rgba_terrain_core::WorldSampler> sampler,
      ws::rgba_terrain_core::TerrainSettings settings =
          terrain_world_profile::settings(),
      ws::rgba_terrain_core::ChannelLayout layout =
          terrain_world_profile::layout());

  // Pure worker entry: one sampled halo -> six ordered passes -> owned chunk.
  // No World, files, diagnostics, renderer or GUI object is touched.
  [[nodiscard]] ws::core::Result<Chunk> generate(
      ws::world::ChunkCoord address,
      const ws::jobs::CancelToken& cancel = {}) const;

  // The same pure pipeline, stopped after a pass. This makes pass behavior
  // testable without maintaining a second reference generator.
  [[nodiscard]] ws::core::Result<Chunk> generate_to(
      ws::world::ChunkCoord address, ProductionPass final_pass,
      const ws::jobs::CancelToken& cancel = {}) const;

  // Valid region-seeded sites whose complete horizontal footprint can touch
  // the requested chunk, sorted by global z/x/rule. Used by generation and
  // headless acceptance; later spawn probing can reject the same structures.
  [[nodiscard]] ws::core::Result<std::vector<ProductionFeatureSite>>
  feature_sites(ws::world::ChunkCoord address,
                const ws::jobs::CancelToken& cancel = {}) const;

  [[nodiscard]] const std::shared_ptr<
      const ws::rgba_terrain_core::WorldSampler>&
  sampler() const noexcept { return sampler_; }

 private:
  std::shared_ptr<const ws::rgba_terrain_core::WorldSampler> sampler_;
  ws::rgba_terrain_core::TerrainSettings settings_;
  ws::rgba_terrain_core::ChannelLayout layout_;
};

[[nodiscard]] std::shared_ptr<
    const ws::rgba_terrain_core::WorldSampler>
make_production_sampler(std::uint32_t seed);

}  // namespace voxel
