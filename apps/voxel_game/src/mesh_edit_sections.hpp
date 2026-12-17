#pragma once

// AO on a visible face depends on the edited cell's complete one-cell
// neighborhood, not only its six face-adjacent neighbors. Return every
// resident section containing a potential face owner, in deterministic order.

#include "world.hpp"

#include <array>
#include <vector>

namespace voxel {

[[nodiscard]] inline std::vector<SectionCoord> mesh_sections_for_edit(
    const World& world, int x, int y, int z) {
  std::array<SectionCoord, 27> unique{};
  std::size_t count = 0;
  for (int dy = -1; dy <= 1; ++dy) {
    for (int dz = -1; dz <= 1; ++dz) {
      for (int dx = -1; dx <= 1; ++dx) {
        const auto cell = section_of(x + dx, y + dy, z + dz, kChunkLayout);
        const SectionCoord candidate = cell.section;
        if (candidate.y < 0 || candidate.y >= kVerticalSections ||
            !world.has_chunk(candidate.x, candidate.z)) {
          continue;
        }
        bool seen = false;
        for (std::size_t i = 0; i < count; ++i) {
          if (unique[i].x == candidate.x && unique[i].y == candidate.y &&
              unique[i].z == candidate.z) {
            seen = true;
            break;
          }
        }
        if (!seen) unique[count++] = candidate;
      }
    }
  }
  return {unique.begin(), unique.begin() + static_cast<std::ptrdiff_t>(count)};
}

}  // namespace voxel
