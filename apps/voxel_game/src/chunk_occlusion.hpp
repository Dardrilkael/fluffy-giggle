// Deterministic section-scale visibility for cave/occlusion culling.
//
// A worker reduces each immutable section snapshot to the open regions that
// touch its six faces and the face-to-face connections through those regions.
// The frame flood follows only those connections. It is conservative: a solid
// frontier section is visible, but cannot propagate through itself; a missing
// section rejects the whole occlusion result rather than hiding unknown work.

#pragma once

#include "block_defs.hpp"
#include "chunk_mesher.hpp"
#include "world.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <vector>

namespace voxel::occlusion {

inline constexpr int kFaceCount = 6;
inline constexpr int kCameraEntry = kFaceCount;
inline constexpr std::uint8_t face_bit(int face) {
  return static_cast<std::uint8_t>(1u << face);
}
inline constexpr int opposite(int face) { return face ^ 1; }

struct SectionVisibility {
  // Any non-occluding component touching a face makes that face a possible
  // entry/exit. Aggregating cells is intentionally conservative: it can retain
  // extra sections, never remove a section whose only path used another cell.
  std::uint8_t open_faces = 0;
  // connections[entry] is the mask of faces reachable from that entry through
  // one connected non-occluding component. The entry bit itself is included.
  std::array<std::uint8_t, kFaceCount> connections{};
  // Owner-frame epoch and entered-face bits need no per-frame set allocation.
  // A section may need several visits: different entries can reach different
  // exits, so one section-wide visited bit would incorrectly suppress paths.
  std::uint64_t epoch = 0;
  std::uint8_t entered = 0;
};

using SectionMap = std::map<SectionCoord, SectionVisibility>;

// A camera section with sky and all four lateral exits is an exposed surface
// scene: section flooding can visit the whole resident world without removing
// useful work. Automatic mode retains frustum-only culling in that case. This
// is a performance heuristic only; it never declares geometry occluded.
[[nodiscard]] inline constexpr bool exposed_surface(
    const SectionVisibility& section) {
  constexpr std::uint8_t kSurfaceExits =
      face_bit(0) | face_bit(2) | face_bit(3) | face_bit(4) | face_bit(5);
  return (section.open_faces & kSurfaceExits) == kSurfaceExits;
}

template <int SizeY>
[[nodiscard]] SectionVisibility build_section_visibility(
    const BasicChunkMeshSnapshot<SizeY>& snapshot) {
  constexpr int kVolume = kChunkSizeX * SizeY * kChunkSizeZ;
  static_assert(kVolume <=
                static_cast<int>(std::numeric_limits<std::uint16_t>::max()));
  // Exactly one section of bounded worker scratch. Queue slots hold linear
  // cell indices; state is set at admission so every cell is queued once.
  // Classify once up front: neighbor probes then read a byte instead of
  // repeatedly decoding the same BlockDef through six incident cells.
  constexpr std::uint8_t kOpen = 1;
  constexpr std::uint8_t kSolid = 2;
  constexpr std::uint8_t kVisited = 3;
  std::array<std::uint8_t, kVolume> state{};
  std::array<std::uint16_t, kVolume> queue{};
  SectionVisibility result;

  for (int y = 0; y < SizeY; ++y) {
    for (int z = 0; z < kChunkSizeZ; ++z) {
      for (int x = 0; x < kChunkSizeX; ++x) {
        const int cell = block_index_for<SizeY>(x, y, z);
        state[static_cast<std::size_t>(cell)] =
            block_def(snapshot.at(x, y, z)).occludes ? kSolid : kOpen;
      }
    }
  }
  for (int y = 0; y < SizeY; ++y) {
    for (int z = 0; z < kChunkSizeZ; ++z) {
      for (int x = 0; x < kChunkSizeX; ++x) {
        const int source = block_index_for<SizeY>(x, y, z);
        if (state[static_cast<std::size_t>(source)] != kOpen) continue;
        std::uint16_t head = 0;
        std::uint16_t tail = 1;
        queue[0] = static_cast<std::uint16_t>(source);
        state[static_cast<std::size_t>(source)] = kVisited;
        std::uint8_t component_faces = 0;
        while (head < tail) {
          const int cell = queue[head++];
          const int cx = cell % kChunkSizeX;
          const int cz = (cell / kChunkSizeX) % kChunkSizeZ;
          const int cy = cell / (kChunkSizeX * kChunkSizeZ);
          if (cy == SizeY - 1) component_faces |= face_bit(0);
          if (cy == 0) component_faces |= face_bit(1);
          if (cx == kChunkSizeX - 1) component_faces |= face_bit(2);
          if (cx == 0) component_faces |= face_bit(3);
          if (cz == kChunkSizeZ - 1) component_faces |= face_bit(4);
          if (cz == 0) component_faces |= face_bit(5);

          for (int face = 0; face < kFaceCount; ++face) {
            const meshing::FaceDir& direction = meshing::kFaces[face];
            const int nx = cx + direction.dx;
            const int ny = cy + direction.dy;
            const int nz = cz + direction.dz;
            if (nx < 0 || nx >= kChunkSizeX || ny < 0 || ny >= SizeY ||
                nz < 0 || nz >= kChunkSizeZ) {
              continue;
            }
            const int neighbor = block_index_for<SizeY>(nx, ny, nz);
            if (state[static_cast<std::size_t>(neighbor)] != kOpen) continue;
            state[static_cast<std::size_t>(neighbor)] = kVisited;
            queue[tail++] = static_cast<std::uint16_t>(neighbor);
          }
        }
        result.open_faces |= component_faces;
        for (int entry = 0; entry < kFaceCount; ++entry) {
          if ((component_faces & face_bit(entry)) != 0) {
            result.connections[static_cast<std::size_t>(entry)] |=
                component_faces;
          }
        }
      }
    }
  }
  return result;
}

struct Visit {
  SectionCoord section{};
  std::uint8_t entry = kCameraEntry;
};

struct FloodScratch {
  std::vector<Visit> queue;
  std::uint64_t epoch = 0;
  std::size_t visited = 0;
};

// Marks every section reachable from start. The camera section conservatively
// uses all its face-touching components; later sections use only the component
// connected to their entry face. A solid frontier is visited but has no exits.
// False means an absent/pending neighbor was reached: callers must retain every
// frustum-visible section because unloaded geometry cannot be classified.
[[nodiscard]] inline bool flood_visible_sections(
    SectionMap& sections, SectionCoord start, FloodScratch& scratch) {
  scratch.queue.clear();
  scratch.visited = 0;
  ++scratch.epoch;
  if (scratch.epoch == 0) {
    for (auto& [address, section] : sections) {
      section.epoch = 0;
      section.entered = 0;
    }
    scratch.epoch = 1;
  }

  const auto initial = sections.find(start);
  if (initial == sections.end()) return false;
  initial->second.epoch = scratch.epoch;
  initial->second.entered = face_bit(kCameraEntry);
  scratch.queue.push_back(Visit{start, kCameraEntry});
  scratch.visited = 1;

  for (std::size_t head = 0; head < scratch.queue.size(); ++head) {
    const Visit visit = scratch.queue[head];
    const auto current = sections.find(visit.section);
    const SectionVisibility& source = current->second;
    const std::uint8_t exits = visit.entry == kCameraEntry
        ? source.open_faces
        : source.connections[visit.entry];
    for (int face = 0; face < kFaceCount; ++face) {
      if ((exits & face_bit(face)) == 0) continue;
      const meshing::FaceDir& direction = meshing::kFaces[face];
      const SectionCoord next{visit.section.x + direction.dx,
                              visit.section.y + direction.dy,
                              visit.section.z + direction.dz};
      if (next.y < 0 || next.y >= kVerticalSections) continue;
      const auto neighbor = sections.find(next);
      if (neighbor == sections.end()) return false;
      const auto entry = static_cast<std::uint8_t>(opposite(face));
      const std::uint8_t entry_bit = face_bit(entry);
      SectionVisibility& destination = neighbor->second;
      if (destination.epoch != scratch.epoch) {
        destination.epoch = scratch.epoch;
        destination.entered = 0;
        ++scratch.visited;
      }
      if ((destination.entered & entry_bit) != 0) continue;
      destination.entered |= entry_bit;
      scratch.queue.push_back(Visit{next, entry});
    }
  }
  return true;
}

[[nodiscard]] inline bool visited(const SectionMap& sections,
                                  SectionCoord address,
                                  const FloodScratch& scratch) {
  const auto found = sections.find(address);
  return found != sections.end() && found->second.epoch == scratch.epoch;
}

}  // namespace voxel::occlusion
