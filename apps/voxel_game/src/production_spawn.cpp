#include "production_spawn.hpp"

#include "block_defs.hpp"

#include <algorithm>
#include <cstdlib>
#include <vector>

namespace voxel {
namespace {

enum class SpawnError : std::int32_t { no_safe_column = 1 };

[[nodiscard]] ws::core::unexpected<ws::core::Error> spawn_error(
    std::string message) {
  return ws::core::fail(static_cast<std::int32_t>(SpawnError::no_safe_column),
                        "voxel.production_spawn", std::move(message));
}

struct Candidate {
  int x = 0;
  int ground_y = -1;
  int z = 0;
  std::int64_t distance_squared = 0;
};

[[nodiscard]] Block block_at(const Chunk& chunk, int x, int y, int z) {
  const auto cell = section_of(x, y, z, kChunkLayout);
  if (cell.section.x != chunk.coord.x || cell.section.z != chunk.coord.z ||
      y < 0 || y >= kWorldHeight) {
    return Block::air;
  }
  return chunk.blocks[static_cast<std::size_t>(
      cell.section.y * kBlocksPerChunk +
      block_index(cell.x, cell.y, cell.z))];
}

// Scanning down to the FIRST occupied cell is important: a dry cave floor is
// not a valid outdoor spawn merely because its own two body cells are empty.
[[nodiscard]] bool safe_column(const Chunk& chunk, int x, int z,
                               int& ground_y) {
  int y = kWorldHeight - 1;
  while (y >= 0 && block_at(chunk, x, y, z) == Block::air) --y;
  if (y < 2 || y + 2 >= kWorldHeight ||
      block_at(chunk, x, y, z) == Block::water ||
      !block_def(block_at(chunk, x, y, z)).collides) {
    return false;
  }
  // The open-sky scan already proves both body cells are air. Verify them
  // explicitly as part of this predicate's contract, plus the support depth.
  if (block_at(chunk, x, y + 1, z) != Block::air ||
      block_at(chunk, x, y + 2, z) != Block::air ||
      !block_def(block_at(chunk, x, y - 1, z)).collides ||
      !block_def(block_at(chunk, x, y - 2, z)).collides) {
    return false;
  }
  ground_y = y + 1;
  return true;
}

[[nodiscard]] bool outside_features(
    int x, int z, const std::vector<ProductionFeatureSite>& sites) {
  for (const ProductionFeatureSite& site : sites) {
    const auto& rule = production_content::kDecorationRules[site.rule_index];
    // One extra cell keeps the player's width out of trunks/foundations too.
    const int radius = rule.horizontal_radius + 1;
    if (std::abs(x - site.x) <= radius && std::abs(z - site.z) <= radius) {
      return false;
    }
  }
  return true;
}

}  // namespace

ws::core::Result<ProductionSpawn> find_production_spawn(
    const ProductionTerrainGenerator& generator, int origin_x, int origin_z,
    int maximum_chunk_radius, const ws::jobs::CancelToken& cancel) {
  if (maximum_chunk_radius < 0) {
    return spawn_error("spawn search radius cannot be negative");
  }
  const auto origin = ws::world::block_of(origin_x, 0, origin_z,
                                          kChunkSizeX, kChunkSizeZ);
  for (int radius = 0; radius <= maximum_chunk_radius; ++radius) {
    if (cancel.cancelled()) return ws::jobs::fail(ws::jobs::JobError::cancelled);
    for (int dz = -radius; dz <= radius; ++dz) {
      for (int dx = -radius; dx <= radius; ++dx) {
        if (radius != 0 && std::max(std::abs(dx), std::abs(dz)) != radius) {
          continue;
        }
        const ws::world::ChunkCoord address{origin.chunk.x + dx,
                                            origin.chunk.z + dz};
        if (!generator.contains(address)) continue;
        auto generated = generator.generate(address, cancel);
        if (!generated) {
          return ws::core::unexpected<ws::core::Error>(generated.error());
        }

        std::vector<Candidate> candidates;
        const int base_x = address.x * kChunkSizeX;
        const int base_z = address.z * kChunkSizeZ;
        for (int z = 0; z < kChunkSizeZ; ++z) {
          for (int x = 0; x < kChunkSizeX; ++x) {
            const int world_x = base_x + x;
            const int world_z = base_z + z;
            int ground_y = -1;
            if (!safe_column(*generated, world_x, world_z, ground_y)) continue;
            const std::int64_t offset_x = world_x - origin_x;
            const std::int64_t offset_z = world_z - origin_z;
            candidates.push_back(Candidate{
                world_x, ground_y, world_z,
                offset_x * offset_x + offset_z * offset_z});
          }
        }
        if (candidates.empty()) continue;
        std::sort(candidates.begin(), candidates.end(),
                  [](const Candidate& a, const Candidate& b) {
          if (a.distance_squared != b.distance_squared) {
            return a.distance_squared < b.distance_squared;
          }
          if (a.z != b.z) return a.z < b.z;
          return a.x < b.x;
        });

        auto sites = generator.feature_sites(address, cancel);
        if (!sites) {
          return ws::core::unexpected<ws::core::Error>(sites.error());
        }
        for (const Candidate& candidate : candidates) {
          if (outside_features(candidate.x, candidate.z, *sites)) {
            return ProductionSpawn{candidate.x, candidate.ground_y,
                                   candidate.z};
          }
        }
      }
    }
  }
  return spawn_error("no safe production spawn column within the search radius");
}

SpawnNeighborhood production_spawn_neighborhood(
    const World& world, const ProductionSpawn& spawn) noexcept {
  SpawnNeighborhood result;
  if (spawn.ground_y < 1 || spawn.ground_y + 1 >= kWorldHeight) return result;
  const auto center = ws::world::block_of(spawn.x, 0, spawn.z,
                                          kChunkSizeX, kChunkSizeZ);
  const bool finite_world = world.horizontal_bounds().has_value();
  if (finite_world && !production_plan_contains(center.chunk)) return result;
  for (int dz = -1; dz <= 1; ++dz) {
    for (int dx = -1; dx <= 1; ++dx) {
      const ws::world::ChunkCoord address{center.chunk.x + dx,
                                          center.chunk.z + dz};
      if (finite_world && !production_plan_contains(address)) continue;
      ++result.required;
      if (world.has_chunk(address.x, address.z)) ++result.resident;
    }
  }
  return result;
}

}  // namespace voxel
