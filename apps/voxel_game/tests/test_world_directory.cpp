// apps/voxel_game - test_world_directory.cpp: the sparse chunk directory's
// contract, seen through the game's own World. No GPU, no window: every
// case builds the data model and checks it against hand-derived addresses.
//
// What this pins down (T2.2):
//   * the world IS the set of loaded chunks - reset_empty() empties it and
//     every read answers its default again;
//   * a read never materializes a chunk, a WRITE refuses an unloaded one;
//   * the seed region is a loader choice, not an extent - x = kSeedSizeX
//     is as outside the world as x = -1;
//   * negative world coordinates belong to NEGATIVE chunks at positive
//     local offsets (the floor-division rule raw / and % get wrong);
//   * the collision envelope follows the loaded set, with an unloaded halo
//     that stops movement while interaction rays still miss unloaded cells.

// No DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN here - test_voxel_logic.cpp owns
// doctest's main for the voxel_logic suite.
#include <doctest/doctest.h>

#include <cstdint>
#include <vector>

#include "world.hpp"

using namespace voxel;

// --- the loaded set ------------------------------------------------------------

TEST_CASE("world directory: reset_empty leaves nothing loaded") {
  World world;
  world.generate(0x5EED1234u);
  REQUIRE(world.chunk_count() ==
          static_cast<std::size_t>(kSeedChunksX) * kSeedChunksZ);

  world.reset_empty();
  CHECK(world.empty());
  CHECK(world.chunk_count() == 0u);

  // Everything reads its default again - the air fill the old fixed
  // volume's reset read back.
  CHECK(world.block_at(0, 0, 0) == Block::air);
  CHECK(world.block_at(0, kChunkSizeY - 1, 0) == Block::air);
  const ColumnMetadata meta = world.column_metadata(0, 0);
  CHECK(meta.biome == Biome::plains);
  CHECK(meta.feature_flags == 0);
}

TEST_CASE("world directory: generate loads exactly the seed region") {
  World world;
  world.generate(0xA11CE5u);

  // The seed region is what the loader fills - NOT a world extent.
  const std::size_t expected =
      static_cast<std::size_t>(kSeedChunksX) * kSeedChunksZ;
  CHECK(world.chunk_count() == expected);

  for (int cz = 0; cz < kSeedChunksZ; ++cz) {
    for (int cx = 0; cx < kSeedChunksX; ++cx) {
      CHECK(world.has_chunk(cx, cz));
    }
  }
  CHECK_FALSE(world.has_chunk(kSeedChunksX, 0));
  CHECK_FALSE(world.has_chunk(0, kSeedChunksZ));
  CHECK_FALSE(world.has_chunk(-1, 0));

  // And each loaded chunk really carries its terrain: the surface column
  // (not the sky - a high sample reads air, which is the honest answer
  // above the ground). kWorldFloor is world.cpp's floor constant (1).
  const int surface = world.surface_height(3, 4);
  CHECK(surface >= 1);
  const Block ground = world.block_at(3, surface, 4);
  CHECK(ground != Block::air);
  CHECK(world.block_at(3, kChunkSizeY - 1, 4) == Block::air);  // open sky

  // The chunk's own storage, not a re-resolved read.
  const Chunk* chunk = world.find_chunk(0, 0);
  REQUIRE(chunk != nullptr);
  CHECK(chunk->blocks[static_cast<std::size_t>(
            block_index(3, surface, 4))] == ground);
}

TEST_CASE("world directory: the loaded set walks z-major") {
  World world;
  // Load in an order that has nothing to do with the address order, so a
  // walk that merely echoed the load order would look different.
  const int addresses[][2] = {{2, 1}, {0, 0}, {1, 1}, {2, 0}, {0, 1}, {1, 0}};
  for (const auto& address : addresses) {
    (void)world.load_chunk(address[0], address[1]);
  }

  std::vector<int> walk;
  world.for_each_chunk([&](int cx, int cz) {
    walk.push_back(cx);
    walk.push_back(cz);
  });
  const std::vector<int> expected{0, 0, 1, 0, 2, 0, 0, 1, 1, 1, 2, 1};
  CHECK(walk == expected);
}

TEST_CASE("world directory: load_chunk is idempotent and keeps its storage") {
  World world;
  Chunk& first = world.load_chunk(4, -2);
  CHECK(world.has_chunk(4, -2));

  // Wrote something, then loaded again: it must be the SAME chunk.
  REQUIRE(world.set_block(4 * kChunkSizeX, 5, -2 * kChunkSizeZ + 3,
                          Block::bricks));
  Chunk& again = world.load_chunk(4, -2);
  CHECK(&again == &first);
  CHECK(world.chunk_count() == 1u);
  CHECK(again.blocks[static_cast<std::size_t>(
          block_index(0, 5, 3))] == Block::bricks);
}

TEST_CASE("world directory: unload_chunk drops the chunk and reverts reads") {
  World world;
  (void)world.load_chunk(3, 3);
  REQUIRE(world.set_block(3 * kChunkSizeX + 1, 9, 3 * kChunkSizeZ + 2,
                          Block::planks));
  REQUIRE(world.set_column_metadata(3 * kChunkSizeX + 1, 3 * kChunkSizeZ + 2,
                                    Biome::desert, 0x5u));

  CHECK(world.unload_chunk(3, 3));
  CHECK_FALSE(world.has_chunk(3, 3));
  CHECK(world.chunk_count() == 0u);

  // The chunk is gone, so its content reads as absence.
  CHECK(world.block_at(3 * kChunkSizeX + 1, 9, 3 * kChunkSizeZ + 2) ==
        Block::air);
  CHECK(world.column_metadata(3 * kChunkSizeX + 1, 3 * kChunkSizeZ + 2)
            .biome == Biome::plains);

  // Dropping a chunk nobody loaded is a no-op, not an error.
  CHECK_FALSE(world.unload_chunk(3, 3));
  CHECK_FALSE(world.unload_chunk(-9, 9));
}

// --- reads never materialize, writes refuse ------------------------------------

TEST_CASE("world directory: a read of an unloaded chunk materializes nothing") {
  World world;
  CHECK(world.block_at(64, 12, 64) == Block::air);
  CHECK(world.surface_height(64, 64) == -1);
  CHECK(world.column_metadata(64, 64).biome == Biome::plains);
  CHECK(world.chunk_data(4, 4).empty());
  CHECK(world.empty());  // the probe above conjured nothing

  // The const lookup agrees, and still creates nothing.
  const World& readonly = world;
  CHECK(readonly.find_chunk(4, 4) == nullptr);
  CHECK(readonly.chunk_count() == 0u);
}

TEST_CASE("world directory: a write refuses an unloaded chunk") {
  World world;
  // Outside the seed region and never loaded: there is no chunk to edit.
  CHECK_FALSE(world.set_block(0, 5, 0, Block::stone));
  CHECK_FALSE(world.set_block(kSeedSizeX + 3, 5, kSeedSizeZ + 3,
                              Block::stone));
  CHECK_FALSE(world.set_block(-3, 5, -3, Block::stone));
  CHECK_FALSE(world.set_column_metadata(-3, -3, Biome::tundra, 1u));
  CHECK(world.empty());

  // Load it and the very same write succeeds - existence is the loader's
  // decision, and nothing here made it implicitly.
  (void)world.load_chunk(0, 0);
  CHECK(world.set_block(0, 5, 0, Block::stone));
  CHECK(world.block_at(0, 5, 0) == Block::stone);
  CHECK(world.chunk_count() == 1u);
}

TEST_CASE("world directory: writes outside the world height are refused") {
  World world;
  (void)world.load_chunk(0, 0);
  CHECK_FALSE(world.set_block(0, -1, 0, Block::stone));
  CHECK(world.set_block(0, kChunkSizeY, 0, Block::stone));
  CHECK_FALSE(world.set_block(0, kWorldHeight, 0, Block::stone));
  CHECK(world.block_at(0, -1, 0) == Block::air);
  CHECK(world.block_at(0, kChunkSizeY, 0) == Block::stone);
  CHECK(world.block_at(0, kWorldHeight, 0) == Block::air);
}

// --- negative addresses --------------------------------------------------------

TEST_CASE("world directory: world x = -1 lives in chunk -1, not chunk 0") {
  World world;
  (void)world.load_chunk(0, 0);
  (void)world.load_chunk(-1, 0);

  // Truncating division would call (-1) / 16 == 0 and hand world x = -1
  // to chunk 0 at local x = -15 - outside that chunk's own span, and an
  // alias of its cell 0. Floor division puts it in chunk -1 at local 15.
  const int west = kChunkSizeX - 1;  // local x of world -1 inside chunk -1
  REQUIRE(world.set_block(-1, 7, 0, Block::glass));
  CHECK(world.block_at(-1, 7, 0) == Block::glass);
  CHECK(world.block_at(west, 7, 0) == Block::air);  // chunk 0 is untouched
  CHECK(world.block_at(kChunkSizeX - 1, 7, 0) == Block::air);

  const Chunk* negative = world.find_chunk(-1, 0);
  REQUIRE(negative != nullptr);
  CHECK(negative->blocks[static_cast<std::size_t>(
            block_index(kChunkSizeX - 1, 7, 0))] == Block::glass);
}

TEST_CASE("world directory: chunk boundaries do not alias each other") {
  World world;
  // Write chunk 1's whole x range and leave chunk 0 unloaded: every cell
  // must read back from chunk 1, and chunk 0 must stay all air. A slot
  // arithmetic slip (a masked or modulo'd address) would show up here as
  // wrongly-mirrored cells or as a write that vanished.
  //
  // Chunk 1 has to be loaded first - the write contract refuses a chunk
  // that has not been loaded, and that refusal is itself the assertion
  // below (chunk 0 never appears, so nothing conjured it).
  (void)world.load_chunk(1, 0);
  for (int lx = 0; lx < kChunkSizeX; ++lx) {
    const int wx = kChunkSizeX + lx;  // chunk 1, local 0..15
    for (int lz = 0; lz < kChunkSizeZ; ++lz) {
      REQUIRE(world.set_block(wx, 4, lz, Block::snow));
    }
  }
  CHECK(world.chunk_count() == 1u);  // the writes never loaded chunk 0
  CHECK_FALSE(world.has_chunk(0, 0));

  for (int lx = 0; lx < kChunkSizeX; ++lx) {
    CHECK(world.block_at(kChunkSizeX + lx, 4, 0) == Block::snow);
    CHECK(world.block_at(lx, 4, 0) == Block::air);  // chunk 0's own cells
  }
  // And chunk 1's own storage holds them by local index.
  const Chunk* chunk = world.find_chunk(1, 0);
  REQUIRE(chunk != nullptr);
  CHECK(chunk->blocks[static_cast<std::size_t>(block_index(15, 4, 0))] ==
        Block::snow);
  CHECK(chunk->blocks[static_cast<std::size_t>(block_index(0, 4, 0))] ==
        Block::snow);
}

TEST_CASE("world directory: a negative chunk's far edge is its own cell") {
  World world;
  (void)world.load_chunk(-2, -1);
  const int base_x = -2 * kChunkSizeX;
  const int base_z = -1 * kChunkSizeZ;
  REQUIRE(world.set_block(base_x + 15, 20, base_z + 15, Block::clay));
  CHECK(world.block_at(base_x + 15, 20, base_z + 15) == Block::clay);
  // Its east/south neighbor is a different chunk and still air.
  CHECK(world.block_at(base_x + 16, 20, base_z + 15) == Block::air);
  CHECK(world.chunk_count() == 1u);
}

// --- edits mark the chunk dirty ------------------------------------------------

TEST_CASE("world directory: an edit marks the chunk dirty exactly once") {
  World world;
  (void)world.load_chunk(0, 0);
  Chunk& chunk = *world.find_chunk(0, 0);
  CHECK(chunk.state.revision == 0u);
  CHECK_FALSE(chunk.state.any_dirty());

  REQUIRE(world.set_block(1, 4, 1, Block::basalt));
  // Both passes owed, but ONE revision: revving per flag would make a job
  // that read the first edit discard on the second.
  CHECK(chunk.state.is_dirty(ws::world::DirtyFlag::kMesh));
  CHECK(chunk.state.is_dirty(ws::world::DirtyFlag::kSave));
  const std::uint64_t revision = chunk.state.revision;
  CHECK(revision == 1u);

  // The same value again is not a change at all: no revision movement.
  CHECK_FALSE(world.set_block(1, 4, 1, Block::basalt));
  CHECK(chunk.state.revision == revision);

  // A second DISTINCT edit while the flags are still set owes nothing
  // either - it is the same outstanding mesh. This is the coalescing the
  // async mesher's newest-wins path depends on.
  REQUIRE(world.set_block(1, 4, 1, Block::peat));
  CHECK(chunk.state.revision == revision);

  // The reference is still the same chunk's state (node-based storage,
  // no reallocation moved it), and clearing the flags is not a change.
  CHECK(&chunk == &*world.find_chunk(0, 0));
  chunk.state.clear_dirty(ws::world::DirtyFlag::kMesh |
                          ws::world::DirtyFlag::kSave);
  CHECK(chunk.state.revision == revision);
  CHECK_FALSE(chunk.state.any_dirty());

  // With the flags cleared, the next edit really is new work and owes a
  // revision - that is how "the cells moved under a running job" resurfaces.
  REQUIRE(world.set_block(1, 4, 1, Block::clay));
  CHECK(chunk.state.revision == revision + 1u);
}

// --- the collision envelope follows the loaded set ----------------------------

TEST_CASE("world directory: the collision grid has no fixed world size") {
  World world;
  // An empty world still answers a VALID grid. Movement treats unloaded
  // cells as solid, but interaction uses the separate visible-data policy.
  const auto empty_grid = world.collision_grid();
  CHECK(empty_grid.valid());
  CHECK(empty_grid.is_solid(0, 20, 0));
  float direction[3] = {0.0f, -1.0f, 0.0f};
  float origin[3] = {0.5f, 40.0f, 0.5f};
  CHECK_FALSE(world.raycast(origin, direction, 64.0f).hit);

  // Load a single chunk far from the origin and the grid follows it: the
  // same downward ray now hits that chunk's blocks.
  (void)world.load_chunk(8, 8);
  for (int y = 0; y < 20; ++y) {
    (void)world.set_block(8 * kChunkSizeX + 2, y, 8 * kChunkSizeZ + 2,
                          Block::stone);
  }
  const auto grid = world.collision_grid();
  CHECK(grid.valid());
  const float far_origin[3] = {8 * kChunkSizeX + 2.5f, 40.0f,
                               8 * kChunkSizeZ + 2.5f};
  const auto hit = world.raycast(far_origin, direction, 64.0f);
  CHECK(hit.hit);
  CHECK(hit.cell.y == 19);

  // And a ray outside the loaded region still misses: the extent is the
  // loaded set, so a fixed world's far border is not implied.
  const float outside[3] = {1.5f, 40.0f, 1.5f};
  CHECK_FALSE(world.raycast(outside, direction, 64.0f).hit);
}

TEST_CASE("world directory: unloading shrinks the collision extent") {
  World world;
  world.generate(0xBEEFu);
  for (int y = 0; y < 30; ++y) {
    for (int x = 0; x < kSeedSizeX; x += 16) {
      (void)world.set_block(x, y, 0, Block::stone);
    }
  }
  float direction[3] = {0.0f, -1.0f, 0.0f};
  float origin[3] = {8.5f, 40.0f, 0.5f};
  CHECK(world.raycast(origin, direction, 64.0f).hit);

  // Drop the chunk that holds the target column and the ray misses
  // again - no stale extent is remembered anywhere.
  CHECK(world.unload_chunk(0, 0));
  CHECK_FALSE(world.raycast(origin, direction, 64.0f).hit);
}

// --- the snapshots of an unloaded chunk ----------------------------------------

TEST_CASE("world directory: an unloaded chunk snapshots as empty air") {
  World world;
  const ChunkMeshSnapshot s = world.snapshot_chunk(40, -7, 3u);
  CHECK(s.cx == 40);
  CHECK(s.cz == -7);
  CHECK(s.revision == 3u);
  bool any_block = false;
  for (int y = 0; y < kChunkSizeY; ++y) {
    for (int z = -1; z <= kChunkSizeZ; ++z) {
      for (int x = -1; x <= kChunkSizeX; ++x) {
        if (s.at(x, y, z) != Block::air) any_block = true;
      }
    }
  }
  CHECK_FALSE(any_block);

  // Which meshes to nothing - the old out-of-extent guard's job, now
  // implied by the data itself.
  std::vector<CpuMeshData> tiles;
  mesh_chunk_snapshot(s, tiles);
  for (const CpuMeshData& tile : tiles) {
    CHECK(tile.vertices.empty());
  }
}

TEST_CASE("world directory: a loaded chunk snapshots its own cells") {
  World world;
  (void)world.load_chunk(2, 2);
  REQUIRE(world.set_block(2 * kChunkSizeX + 5, 11, 2 * kChunkSizeZ + 3,
                          Block::iron_ore));
  const ChunkMeshSnapshot s = world.snapshot_chunk(2, 2, 1u);
  CHECK(s.at(5, 11, 3) == Block::iron_ore);
  CHECK(s.at(6, 11, 3) == Block::air);
  // The halo reads air for the (unloaded) neighbours rather than aliasing
  // this chunk's own edge cells.
  CHECK(s.at(-1, 11, 3) == Block::air);
  CHECK(s.at(kChunkSizeX, 11, 3) == Block::air);
}

// --- occlusion at the loaded region's edge -------------------------------------

TEST_CASE("world directory: an unloaded neighbour occludes like the old border") {
  World world;
  // A single loaded chunk ringed by void: a solid cell flush against its
  // east face has no open face there, so it is not exposed - the same
  // answer the fixed volume's out-of-bounds side gave.
  const int x0 = 4 * kChunkSizeX;
  const int z0 = 4 * kChunkSizeZ;
  (void)world.load_chunk(4, 4);
  for (int y = 3; y <= 8; ++y) {
    for (int z = 0; z < kChunkSizeZ; ++z) {
      for (int x = 0; x < kChunkSizeX; ++x) {
        (void)world.set_block(x0 + x, y, z0 + z, Block::stone);
      }
    }
  }
  // An interior cell is buried on all six sides.
  CHECK_FALSE(world.is_exposed(x0 + 8, 6, z0 + 8));
  // A cell on the loaded region's boundary also reports buried: its
  // outboard face faces an unloaded chunk, which reads solid.
  CHECK_FALSE(world.is_exposed(x0 + kChunkSizeX - 1, 6, z0 + 8));

  // Load the neighbour and the same face opens - so streaming a chunk in
  // is what changes the answer, not a bounds table.
  (void)world.load_chunk(5, 4);
  CHECK(world.is_exposed(x0 + kChunkSizeX - 1, 6, z0 + 8));
}