#pragma once

// One-release compatibility alias: generic chunk storage moved to
// ws::world in T2.1 (production plan Phase 2) - chunk storage is world
// machinery, not a gameplay rule. This keeps the old spelling compiling
// for consumers that have not migrated yet; remove it in the release
// after T2.1 ships (the voxel game already includes the ws::world path).
//
// tests/test_chunked_grid_alias.cpp pins that the two spellings name the
// same template, so nobody forks the implementation back into this lib.

#include <ws/world/chunked_grid3d.hpp>

namespace ws::gameplay {

template <class T, int ChunksX, int ChunksZ,
          int ChunkSizeX, int ChunkSizeY, int ChunkSizeZ>
using ChunkedGrid3D = ws::world::ChunkedGrid3D<T, ChunksX, ChunksZ,
                                               ChunkSizeX, ChunkSizeY,
                                               ChunkSizeZ>;

}  // namespace ws::gameplay