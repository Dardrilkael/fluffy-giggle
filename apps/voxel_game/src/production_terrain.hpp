#pragma once

#include <cstdint>
#include <memory>

#include <ws/jobs/job_system.hpp>
#include <ws/rgba_terrain_core/world_sampler.hpp>
#include <ws/world/coords.hpp>

#include "terrain_world_profile.hpp"
#include "world.hpp"

namespace voxel {

// True only when all 16x16 columns of an address fit the finite production plan.
[[nodiscard]] bool production_plan_contains(
    ws::world::ChunkCoord address) noexcept;

class ProductionTerrainGenerator {
 public:
  explicit ProductionTerrainGenerator(
      std::shared_ptr<const ws::rgba_terrain_core::WorldSampler> sampler,
      ws::rgba_terrain_core::TerrainSettings settings =
          terrain_world_profile::settings(),
      ws::rgba_terrain_core::ChannelLayout layout =
          terrain_world_profile::layout());

  // Pure worker entry: sampler region -> typed volume -> owned game chunk.
  // No World, files, diagnostics, renderer or GUI object is touched.
  [[nodiscard]] ws::core::Result<Chunk> generate(
      ws::world::ChunkCoord address,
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
