#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "chunk_mesher.hpp"

#include <cmath>
#include <cstddef>
#include <vector>

namespace {

using voxel::BasicChunkMeshSnapshot;
using voxel::Block;

template <int SizeY>
void fill_strata(BasicChunkMeshSnapshot<SizeY>& snapshot) {
  snapshot.cx = -2;
  snapshot.cy = -3;
  snapshot.cz = 4;
  for (int y = -1; y <= SizeY; ++y) {
    for (int z = -1; z <= voxel::kChunkSizeZ; ++z) {
      for (int x = -1; x <= voxel::kChunkSizeX; ++x) {
        const bool interior = x >= 0 && x < voxel::kChunkSizeX && y >= 0 &&
                              y < SizeY && z >= 0 && z < voxel::kChunkSizeZ;
        snapshot.blocks[BasicChunkMeshSnapshot<SizeY>::index(x, y, z)] =
            interior ? Block::stone : Block::air;
      }
    }
  }
}

[[nodiscard]] double horizontal_area(const std::vector<voxel::CpuMeshData>& meshes,
                                     int internal_y) {
  double area = 0.0;
  for (const auto& mesh : meshes) {
    for (std::size_t i = 0; i < mesh.indices.size(); i += 3) {
      const auto& a = mesh.vertices[mesh.indices[i]].pos;
      const auto& b = mesh.vertices[mesh.indices[i + 1]].pos;
      const auto& c = mesh.vertices[mesh.indices[i + 2]].pos;
      if (std::abs(a[1] - static_cast<float>(internal_y)) < 0.001f &&
          std::abs(b[1] - a[1]) < 0.001f &&
          std::abs(c[1] - a[1]) < 0.001f) {
        const float ux = b[0] - a[0], uz = b[2] - a[2];
        const float vx = c[0] - a[0], vz = c[2] - a[2];
        area += 0.5 * std::abs(ux * vz - uz * vx);
      }
    }
  }
  return area;
}

}  // namespace

TEST_CASE("chunk layout: signed vertical addressing uses floor division") {
  constexpr voxel::ChunkLayout cubic{16, 16, 16};
  const auto cell = voxel::section_of(-1, -17, 16, cubic);
  CHECK(cell.section == voxel::SectionCoord{-1, -2, 1});
  CHECK(cell.x == 15);
  CHECK(cell.y == 15);
  CHECK(cell.z == 0);
  CHECK(voxel::block_index_for<16>(1, 2, 3) == 1 + 3 * 16 + 2 * 256);
  CHECK(voxel::kChunkLayout.blocks() == voxel::kBlocksPerChunk);
}

TEST_CASE("chunk layout: vertical halos suppress internal section faces") {
  BasicChunkMeshSnapshot<16> lower{};
  BasicChunkMeshSnapshot<16> upper{};
  lower.cy = 0;
  upper.cy = 1;
  for (int y = -1; y <= 16; ++y) {
    for (int z = -1; z <= 16; ++z) {
      for (int x = -1; x <= 16; ++x) {
        const bool interior = x >= 0 && x < 16 && y >= 0 && y < 16 && z >= 0 &&
                              z < 16;
        lower.blocks[lower.index(x, y, z)] = interior ? Block::stone : Block::air;
        upper.blocks[upper.index(x, y, z)] = interior ? Block::stone : Block::air;
      }
    }
  }
  // The neighboring section is stone across each internal seam.
  for (int z = 0; z < 16; ++z) {
    for (int x = 0; x < 16; ++x) {
      lower.blocks[lower.index(x, 16, z)] = Block::stone;
      upper.blocks[upper.index(x, -1, z)] = Block::stone;
    }
  }
  std::vector<voxel::CpuMeshData> meshes;
  voxel::mesh_chunk_snapshot_for(lower, meshes);
  CHECK(horizontal_area(meshes, -16) == doctest::Approx(0.0));
  voxel::mesh_chunk_snapshot_for(upper, meshes);
  CHECK(horizontal_area(meshes, -16) == doctest::Approx(0.0));

  // Removing the upper neighbor exposes exactly the shared 16x16 plane.
  for (int z = 0; z < 16; ++z) {
    for (int x = 0; x < 16; ++x) {
      lower.blocks[lower.index(x, 16, z)] = Block::air;
    }
  }
  voxel::mesh_chunk_snapshot_for(lower, meshes);
  CHECK(horizontal_area(meshes, -16) == doctest::Approx(256.0));
}

TEST_CASE("chunk layout: vertical origins preserve the game/render transform") {
  BasicChunkMeshSnapshot<16> snapshot{};
  snapshot.cy = -2;
  snapshot.blocks[snapshot.index(0, 0, 0)] = Block::stone;
  std::vector<voxel::CpuMeshData> meshes;
  voxel::mesh_chunk_snapshot_for(snapshot, meshes);
  float min_render_y = 1.0e9f;
  float max_render_y = -1.0e9f;
  for (const auto& mesh : meshes) {
    for (const auto& vertex : mesh.vertices) {
      min_render_y = std::min(min_render_y, vertex.pos[1]);
      max_render_y = std::max(max_render_y, vertex.pos[1]);
    }
  }
  CHECK(min_render_y == doctest::Approx(31.0f));
  CHECK(max_render_y == doctest::Approx(32.0f));
}

TEST_CASE("chunk layout: default dimensions retain the known greedy mesh") {
  BasicChunkMeshSnapshot<voxel::kChunkSizeY> snapshot{};
  fill_strata(snapshot);
  std::vector<voxel::CpuMeshData> meshes;
  voxel::mesh_chunk_snapshot(snapshot, meshes);
  std::size_t vertices = 0;
  std::size_t indices = 0;
  for (const auto& mesh : meshes) {
    vertices += mesh.vertices.size();
    indices += mesh.indices.size();
  }
  // A dense isolated 16x64x16 stone section: six merged quads.
  CHECK(vertices == 24);
  CHECK(indices == 36);
}

TEST_CASE("chunk layout: World addresses and meshes across Y=63/64") {
  voxel::World world;
  (void)world.load_chunk(-1, 0);
  REQUIRE(world.set_block(-1, voxel::kChunkSizeY - 1, 0, Block::stone));
  REQUIRE(world.set_block(-1, voxel::kChunkSizeY, 0, Block::stone));
  CHECK(world.block_at(-1, 63, 0) == Block::stone);
  CHECK(world.block_at(-1, 64, 0) == Block::stone);
  CHECK(world.chunk_data(-1, 0, 0).size() ==
        static_cast<std::size_t>(voxel::kBlocksPerChunk));
  CHECK(world.chunk_data(-1, 1, 0).size() ==
        static_cast<std::size_t>(voxel::kBlocksPerChunk));
  CHECK(world.chunk_data(-1, 2, 0).empty());

  const auto lower = world.snapshot_chunk(-1, 0, 0, 7u);
  const auto upper = world.snapshot_chunk(-1, 1, 0, 8u);
  CHECK(lower.at(15, voxel::kChunkSizeY, 0) == Block::stone);
  CHECK(upper.at(15, -1, 0) == Block::stone);
  std::vector<voxel::CpuMeshData> meshes;
  voxel::mesh_chunk_snapshot(lower, meshes);
  CHECK(horizontal_area(meshes, -64) == doctest::Approx(0.0));
  voxel::mesh_chunk_snapshot(upper, meshes);
  CHECK(horizontal_area(meshes, -64) == doctest::Approx(0.0));
}

TEST_CASE("chunk layout: upper and lower edits dirty independently") {
  voxel::World world;
  voxel::Chunk& chunk = world.load_chunk(0, 0);
  chunk.mesh_dirty_sections = 0;
  chunk.meshing_sections = 0;
  REQUIRE(world.set_block(0, 63, 0, Block::stone));
  CHECK(chunk.mesh_dirty_sections == 1u);
  REQUIRE(world.set_block(0, 64, 0, Block::stone));
  CHECK(chunk.mesh_dirty_sections == 3u);
  CHECK(world.block_at(0, 63, 0) == Block::stone);
  CHECK(world.block_at(0, 64, 0) == Block::stone);
}
