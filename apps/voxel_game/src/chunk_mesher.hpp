// apps/voxel_game - greedy meshing shared by production and layout benchmarks.
// Include this from the implementation TU, not from block_defs.hpp: the block
// table intentionally depends on the world vocabulary.

#pragma once

#include "block_defs.hpp"
#include "texture_atlas.hpp"
#include "world.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace voxel::meshing {

struct FaceDir {
  int dx, dy, dz;
  float normal[3];
};

inline constexpr FaceDir kFaces[6] = {
    {0, 1, 0, {0.0f, 1.0f, 0.0f}},
    {0, -1, 0, {0.0f, -1.0f, 0.0f}},
    {1, 0, 0, {1.0f, 0.0f, 0.0f}},
    {-1, 0, 0, {-1.0f, 0.0f, 0.0f}},
    {0, 0, 1, {0.0f, 0.0f, 1.0f}},
    {0, 0, -1, {0.0f, 0.0f, -1.0f}},
};

// Game-space tangent bases with u x v = n. Side faces keep U horizontal and
// V vertical, preserving the grass-side texture orientation.
inline constexpr float kUVB[6][2][3] = {
    {{1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f}},
    {{1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}},
    {{0.0f, 0.0f, -1.0f}, {0.0f, 1.0f, 0.0f}},
    {{0.0f, 0.0f, 1.0f}, {0.0f, 1.0f, 0.0f}},
    {{1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}},
    {{-1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}},
};

struct FaceLighting {
  std::array<std::uint8_t, 4> ao{3, 3, 3, 3};
  std::array<std::uint8_t, 4> light{0, 0, 0, 0};
};

[[nodiscard]] inline bool uniform_lighting(const FaceLighting& lighting) {
  const auto uniform = [](const std::array<std::uint8_t, 4>& values) {
    return values[0] == values[1] && values[0] == values[2] &&
           values[0] == values[3];
  };
  return uniform(lighting.ao) && uniform(lighting.light);
}

[[nodiscard]] inline bool same_lighting(const FaceLighting& left,
                                        const FaceLighting& right) {
  return left.ao == right.ao && left.light == right.light;
}

// The source face's exterior plane supplies all nine possible probes. With
// the tangent bases above, corner 00 is (-U,-V), 10 (+U,-V), 11 (+U,+V)
// and 01 (-U,+V). A one-cell snapshot halo is therefore sufficient even at
// a section corner. Light stays reserved until Phase 5; keeping its complete
// signature here now prevents a later light implementation merging unequal
// quads accidentally.
template <int SizeY>
[[nodiscard]] FaceLighting face_lighting(
    const BasicChunkMeshSnapshot<SizeY>& snapshot, int fi, int x, int y, int z) {
  const FaceDir& face = kFaces[fi];
  const int exterior[3] = {x + face.dx, y + face.dy, z + face.dz};
  const int u[3] = {static_cast<int>(kUVB[fi][0][0]),
                    static_cast<int>(kUVB[fi][0][1]),
                    static_cast<int>(kUVB[fi][0][2])};
  const int v[3] = {static_cast<int>(kUVB[fi][1][0]),
                    static_cast<int>(kUVB[fi][1][1]),
                    static_cast<int>(kUVB[fi][1][2])};
  constexpr int signs[4][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, 1}};
  const auto occludes = [&](int du, int dv) {
    return block_def(snapshot.at(exterior[0] + du * u[0] + dv * v[0],
                                 exterior[1] + du * u[1] + dv * v[1],
                                 exterior[2] + du * u[2] + dv * v[2]))
        .occludes;
  };
  FaceLighting lighting;
  for (int corner = 0; corner < 4; ++corner) {
    const int du = signs[corner][0];
    const int dv = signs[corner][1];
    const int side_u = occludes(du, 0) ? 1 : 0;
    const int side_v = occludes(0, dv) ? 1 : 0;
    const int diagonal = occludes(du, dv) ? 1 : 0;
    lighting.ao[static_cast<std::size_t>(corner)] = static_cast<std::uint8_t>(
        side_u != 0 && side_v != 0 ? 0 : 3 - side_u - side_v - diagonal);
  }
  return lighting;
}

inline void emit_quad(CpuMeshData& out, int fi, int tile, int ox, int oy,
                      int oz, int sa, int pu, int pv, int w, int h, int u_len,
                      int v_len, const FaceLighting& lighting) {
  const FaceDir& face = kFaces[fi];
  const int ux = static_cast<int>(kUVB[fi][0][0]);
  const int uy = static_cast<int>(kUVB[fi][0][1]);
  const int uz = static_cast<int>(kUVB[fi][0][2]);
  const int vx = static_cast<int>(kUVB[fi][1][0]);
  const int vy = static_cast<int>(kUVB[fi][1][1]);
  const int vz = static_cast<int>(kUVB[fi][1][2]);

  const auto cell_of = [&](int s, int pU, int pV) {
    int lx = 0, ly = 0, lz = 0;
    lx += ux != 0 ? (ux > 0 ? pU : u_len - 1 - pU) : 0;
    ly += uy != 0 ? (uy > 0 ? pU : u_len - 1 - pU) : 0;
    lz += uz != 0 ? (uz > 0 ? pU : u_len - 1 - pU) : 0;
    lx += vx != 0 ? (vx > 0 ? pV : v_len - 1 - pV) : 0;
    ly += vy != 0 ? (vy > 0 ? pV : v_len - 1 - pV) : 0;
    lz += vz != 0 ? (vz > 0 ? pV : v_len - 1 - pV) : 0;
    if (face.dx != 0) lx = s;
    if (face.dy != 0) ly = s;
    if (face.dz != 0) lz = s;
    return std::array<int, 3>{ox + lx, oy + ly, oz + lz};
  };

  const auto c00 = cell_of(sa, pu, pv);
  const auto cW0 = cell_of(sa, pu + w - 1, pv);
  const auto c0H = cell_of(sa, pu, pv + h - 1);
  const auto cWH = cell_of(sa, pu + w - 1, pv + h - 1);
  float pmin[3] = {1e9f, 1e9f, 1e9f};
  float pmax[3] = {-1e9f, -1e9f, -1e9f};
  for (const auto& c : {c00, cW0, c0H, cWH}) {
    for (int a = 0; a < 3; ++a) {
      pmin[a] = std::min(pmin[a], static_cast<float>(c[a]));
      pmax[a] = std::max(pmax[a], static_cast<float>(c[a] + 1));
    }
  }
  const float nrm[3] = {face.normal[0], face.normal[1], face.normal[2]};
  const int na = nrm[0] != 0.0f ? 0 : (nrm[1] != 0.0f ? 1 : 2);
  const float plane = nrm[na] > 0.0f ? pmax[na] : pmin[na];
  const float* ub = kUVB[fi][0];
  const float* vb = kUVB[fi][1];
  float anchor[3];
  for (int a = 0; a < 3; ++a) {
    const bool negative_u = ub[a] < 0.0f;
    const bool negative_v = vb[a] < 0.0f;
    anchor[a] = (negative_u || negative_v) ? pmax[a] : pmin[a];
  }
  anchor[na] = plane;
  const float eu = static_cast<float>(w);
  const float ev = static_cast<float>(h);
  const float signs[4][2] = {{0.0f, 0.0f}, {1.0f, 0.0f},
                             {1.0f, 1.0f}, {0.0f, 1.0f}};
  float corners[4][3];
  for (int ci = 0; ci < 4; ++ci) {
    const float su = signs[ci][0] * eu;
    const float sv = signs[ci][1] * ev;
    corners[ci][0] = anchor[0] + su * ub[0] + sv * vb[0];
    corners[ci][1] = anchor[1] + su * ub[1] + sv * vb[1];
    corners[ci][2] = anchor[2] + su * ub[2] + sv * vb[2];
  }
  const std::uint32_t base = static_cast<std::uint32_t>(out.vertices.size());
  for (int ci = 0; ci < 4; ++ci) {
    CpuMeshVertex vertex;
    vertex.pos[0] = game_to_render(corners[ci][0], 0);
    vertex.pos[1] = game_to_render(corners[ci][1], 1);
    vertex.pos[2] = game_to_render(corners[ci][2], 2);
    vertex.normal[0] = nrm[0];
    vertex.normal[1] = -nrm[1];
    vertex.normal[2] = -nrm[2];
    vertex.uv[0] = signs[ci][0] * eu;
    vertex.uv[1] = (1.0f - signs[ci][1]) * ev;
    vertex.tile = static_cast<std::uint8_t>(tile);
    vertex.ao = lighting.ao[static_cast<std::size_t>(ci)];
    vertex.light = lighting.light[static_cast<std::size_t>(ci)];
    out.vertices.push_back(vertex);
  }
  out.indices.push_back(base + 0);
  out.indices.push_back(base + 1);
  out.indices.push_back(base + 2);
  out.indices.push_back(base + 2);
  out.indices.push_back(base + 3);
  out.indices.push_back(base + 0);
}

[[nodiscard]] inline bool is_cutout(Block block) noexcept {
  return block_def(block).render_class == RenderClass::cutout;
}

[[nodiscard]] inline bool hides_face(Block owner, Block neighbor) noexcept {
  const BlockDef& neighbor_def = block_def(neighbor);
  if (!neighbor_def.solid) return false;
  if (is_cutout(owner)) return true;
  return neighbor_def.occludes;
}

template <int SizeY>
using FaceTileCache =
    std::array<std::int8_t,
               6u * static_cast<std::size_t>(kChunkSizeX * SizeY * kChunkSizeZ)>;

template <int SizeY>
struct ClassifiedChunkFaces {
  FaceTileCache<SizeY> tiles{};
  FaceTileCache<SizeY> render_classes{};

  [[nodiscard]] const std::int8_t& operator[](std::size_t index) const {
    return tiles[index];
  }
};

template <int SizeY>
[[nodiscard]] ClassifiedChunkFaces<SizeY> classify_chunk_faces(
    const BasicChunkMeshSnapshot<SizeY>& snapshot) {
  ClassifiedChunkFaces<SizeY> classified{};
  classified.tiles.fill(static_cast<std::int8_t>(-1));
  classified.render_classes.fill(static_cast<std::int8_t>(-1));
  constexpr int kCells = kChunkSizeX * SizeY * kChunkSizeZ;

  for (int y = 0; y < SizeY; ++y) {
    for (int z = 0; z < kChunkSizeZ; ++z) {
      for (int x = 0; x < kChunkSizeX; ++x) {
        const std::size_t cell =
            static_cast<std::size_t>(block_index_for<SizeY>(x, y, z));
        const Block type = snapshot.at(x, y, z);
        if (type == Block::air) continue;
        const std::size_t type_index = static_cast<std::size_t>(type);
        if (type_index >= static_cast<std::size_t>(Block::count_)) continue;

        for (int fi = 0; fi < 6; ++fi) {
          int tile = atlas::kTileFor[type_index][fi];
          if (type == Block::water && fi >= 2 && tile < 0) {
            tile = atlas::kTileFor[type_index][0];
          }
          if (tile < 0 || tile >= atlas::kTileCount) continue;
          const FaceDir& face = kFaces[fi];
          const Block neighbor =
              snapshot.at(x + face.dx, y + face.dy, z + face.dz);
          if (type == Block::water) {
            if (neighbor == Block::water || is_solid(neighbor)) continue;
          } else if (hides_face(type, neighbor)) {
            continue;
          }
          const std::size_t face_index =
              static_cast<std::size_t>(fi) * kCells + cell;
          classified.tiles[face_index] = static_cast<std::int8_t>(tile);
          classified.render_classes[face_index] =
              static_cast<std::int8_t>(block_def(type).render_class);
        }
      }
    }
  }
  return classified;
}

template <int SizeY>
void greedy_faces(const BasicChunkMeshSnapshot<SizeY>& snapshot,
                  const ClassifiedChunkFaces<SizeY>& faces, int fi, int cx,
                  int cy, int cz, std::vector<CpuMeshData>& outputs) {
  const FaceDir& face = kFaces[fi];
  const int ox = cx * kChunkSizeX;
  const int oy = cy * SizeY;
  const int oz = cz * kChunkSizeZ;
  const int ux = static_cast<int>(kUVB[fi][0][0]);
  const int uy = static_cast<int>(kUVB[fi][0][1]);
  const int uz = static_cast<int>(kUVB[fi][0][2]);
  const int vx = static_cast<int>(kUVB[fi][1][0]);
  const int vy = static_cast<int>(kUVB[fi][1][1]);
  const int vz = static_cast<int>(kUVB[fi][1][2]);
  const int u_len = (ux != 0) ? kChunkSizeX : (uy != 0) ? SizeY : kChunkSizeZ;
  const int v_len = (vx != 0) ? kChunkSizeX : (vy != 0) ? SizeY : kChunkSizeZ;
  const int a_len = (face.dy != 0) ? SizeY
                    : (face.dx != 0) ? kChunkSizeX
                                     : kChunkSizeZ;

  const auto cell_of = [&](int s, int pU, int pV) {
    int lx = 0, ly = 0, lz = 0;
    lx += ux != 0 ? (ux > 0 ? pU : u_len - 1 - pU) : 0;
    ly += uy != 0 ? (uy > 0 ? pU : u_len - 1 - pU) : 0;
    lz += uz != 0 ? (uz > 0 ? pU : u_len - 1 - pU) : 0;
    lx += vx != 0 ? (vx > 0 ? pV : v_len - 1 - pV) : 0;
    ly += vy != 0 ? (vy > 0 ? pV : v_len - 1 - pV) : 0;
    lz += vz != 0 ? (vz > 0 ? pV : v_len - 1 - pV) : 0;
    if (face.dx != 0) lx = s;
    if (face.dy != 0) ly = s;
    if (face.dz != 0) lz = s;
    return std::array<int, 3>{lx, ly, lz};
  };

  constexpr std::size_t kMaxPlaneArea =
      static_cast<std::size_t>(SizeY) * kChunkSizeX;
  constexpr std::size_t kMaskCount = atlas::kTileCount * kRenderClassCount;
  std::array<std::array<std::uint8_t, kMaxPlaneArea>, kMaskCount> masks{};
  constexpr int kCells = kChunkSizeX * SizeY * kChunkSizeZ;
  const std::size_t face_offset = static_cast<std::size_t>(fi) * kCells;

  for (int sa = 0; sa < a_len; ++sa) {
    std::array<bool, kMaskCount> active_masks{};
    std::array<FaceLighting, kMaxPlaneArea> lighting{};
    for (int pu = 0; pu < u_len; ++pu) {
      for (int pv = 0; pv < v_len; ++pv) {
        const auto cell = cell_of(sa, pu, pv);
        const std::size_t source_index =
            face_offset + static_cast<std::size_t>(
                              block_index_for<SizeY>(cell[0], cell[1], cell[2]));
        const std::int8_t tile_id = faces.tiles[source_index];
        if (tile_id < 0) continue;
        const std::size_t tile = static_cast<std::size_t>(tile_id);
        const std::size_t render_class = static_cast<std::size_t>(
            faces.render_classes[source_index]);
        if (render_class >= kRenderClassCount) continue;
        const std::size_t mask = render_class * atlas::kTileCount + tile;
        const std::size_t mask_index = static_cast<std::size_t>(pu) * v_len + pv;
        masks[mask][mask_index] = 1;
        lighting[mask_index] =
            face_lighting(snapshot, fi, cell[0], cell[1], cell[2]);
        active_masks[mask] = true;
      }
    }

    for (std::size_t mask_index = 0; mask_index < kMaskCount; ++mask_index) {
      if (!active_masks[mask_index]) continue;
      const std::size_t render_class = mask_index / atlas::kTileCount;
      const int tile = static_cast<int>(mask_index % atlas::kTileCount);
      auto& mask = masks[mask_index];
      for (int pu = 0; pu < u_len; ++pu) {
        for (int pv = 0; pv < v_len; ++pv) {
          const std::size_t idx = static_cast<std::size_t>(pu) * v_len + pv;
          if (mask[idx] == 0) continue;
          const FaceLighting& quad_lighting = lighting[idx];
          // Repeating four unequal per-cell corner values over a larger quad
          // is not bilinearly equivalent to the source faces. Keep those
          // faces 1x1; uniform signatures merge only when every corner value
          // (AO and reserved light) matches. Flat AO3/light0 planes therefore
          // retain exactly the old greedy geometry.
          const bool mergeable = uniform_lighting(quad_lighting);
          const auto compatible = [&](std::size_t probe) {
            return mergeable && mask[probe] != 0 &&
                   same_lighting(quad_lighting, lighting[probe]);
          };
          int w = 1;
          while (pu + w < u_len &&
                 compatible(idx + static_cast<std::size_t>(w) * v_len)) {
            ++w;
          }
          int h = 1;
          bool grew = true;
          while (grew && pv + h < v_len) {
            for (int k = 0; k < w; ++k) {
              const std::size_t probe =
                  static_cast<std::size_t>(pu + k) * v_len +
                  static_cast<std::size_t>(pv + h);
              if (!compatible(probe)) {
                grew = false;
                break;
              }
            }
            if (grew) ++h;
          }
          for (int dw = 0; dw < w; ++dw) {
            for (int dh = 0; dh < h; ++dh) {
              mask[static_cast<std::size_t>(pu + dw) * v_len +
                   static_cast<std::size_t>(pv + dh)] = 0;
            }
          }
          if (render_class >= outputs.size()) continue;
          emit_quad(outputs[render_class], fi, tile, ox, oy, oz, sa, pu, pv,
                    w, h, u_len, v_len, quad_lighting);
        }
      }
    }
  }
}

}  // namespace voxel::meshing

namespace voxel {

template <int SizeY>
void mesh_chunk_snapshot_for(const BasicChunkMeshSnapshot<SizeY>& snapshot,
                             std::vector<CpuMeshData>& class_meshes) {
  class_meshes.resize(kRenderClassCount);
  for (std::size_t i = 0; i < class_meshes.size(); ++i) {
    auto& geometry = class_meshes[i];
    geometry.render_class = static_cast<RenderClass>(i);
    geometry.vertices.clear();
    geometry.indices.clear();
  }
  const meshing::ClassifiedChunkFaces<SizeY> cache =
      meshing::classify_chunk_faces(snapshot);
  for (int fi = 0; fi < 6; ++fi) {
    meshing::greedy_faces<SizeY>(snapshot, cache, fi, snapshot.cx, snapshot.cy,
                                 snapshot.cz, class_meshes);
  }
}

}  // namespace voxel
