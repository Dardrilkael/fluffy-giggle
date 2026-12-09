// Safe production spawn selection and entry-residency policy. Spawn probing
// owns temporary generated chunks; it never requires or populates a World.
#pragma once

#include <cstddef>

#include <ws/core/result.hpp>
#include <ws/jobs/job_system.hpp>
#include <ws/world/coords.hpp>

#include "production_terrain.hpp"
#include "world.hpp"

namespace voxel {

struct ProductionSpawn {
  int x = 0;
  // The first empty body cell, immediately above the supporting block.
  int ground_y = -1;
  int z = 0;

  friend bool operator==(const ProductionSpawn&,
                         const ProductionSpawn&) = default;
};

// Searches deterministic chunk rings around a signed game-space column. Every
// accepted column has open sky, no water, three supporting collision cells and
// two empty body cells, and lies outside every generated feature footprint.
[[nodiscard]] ws::core::Result<ProductionSpawn> find_production_spawn(
    const ProductionTerrainGenerator& generator, int origin_x = 0,
    int origin_z = 0, int maximum_chunk_radius = 4,
    const ws::jobs::CancelToken& cancel = {});

struct SpawnNeighborhood {
  std::size_t required = 0;
  std::size_t resident = 0;

  [[nodiscard]] bool ready() const noexcept {
    return required != 0 && resident == required;
  }
};

// The 3x3 columns around the player's center, clipped at the finite plan edge.
// Cells outside the plan need no request: the collision boundary is solid.
[[nodiscard]] SpawnNeighborhood production_spawn_neighborhood(
    const World& world, const ProductionSpawn& spawn) noexcept;

}  // namespace voxel
