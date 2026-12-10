# ws::world - CLAUDE.md

## What this lib is

The generic world-storage vocabulary: what a chunk address IS, and what a
store owning chunks owes its readers. It holds no gameplay rule and knows
nothing about blocks, terrain, rendering or saving - those are the
consumers (`apps/voxel_game`, `ws::gameplay`).

It exists because the voxel game outgrew a fixed world. Everything here is
written for the streaming world the plan's Phase 2 builds on top of it:
chunk addresses that go negative, revisions an async mesher can coalesce
on, dirty flags that say WHICH pass still owes work, and lifecycle states
that pin which transitions loading, meshing, saving and eviction may make.

Header-only. INTERFACE target, no `.cpp` files.

## Contents

- `coords.hpp` - `ChunkCoord` / `BlockCoord` and the floor-division
  helpers around them (`floor_div`, `floor_mod`, `chunk_of`, `block_of`,
  `world_x_of`, `world_z_of`). Everything downstream uses these instead of
  raw `/` and `%`: C++ truncates toward zero, so `(-1) / 16 == 0` would
  put a block at world x = -1 in chunk 0 at local x = -15, outside that
  chunk's own span.
- `chunk_state.hpp` - `DirtyFlag` + `ChunkState` (revision, dirty flags,
  lifecycle). The revision answers "did the content move underneath a job
  that read it?"; the flags answer "which pass still has to run?".
- `chunk_lifecycle.hpp` - the generic `absent -> requested -> generating ->
  resident -> dirty -> meshing -> ready_to_upload -> saving -> evictable`
  vocabulary, its exact legal-edge table, `transition`, and the payload /
  in-flight predicates. Cancellation and failure edges are explicit; an
  illegal edge leaves the state unchanged, and saving never jumps directly
  to eviction.
- `chunk_directory.hpp` - `ChunkDirectory<ChunkT>`, the sparse
  address -> chunk map the streaming world actually loads from, with
  `load` / `find` / `unload` / `clear` / `for_each` / `bounds` and the
  z-major `ChunkAddressLess` that pins its iteration order. This is the
  shape that replaced the fixed volume; the voxel app's `World` is a
  `ChunkDirectory` plus its own block/column payload.
- `chunked_grid3d.hpp` - `ChunkedGrid3D`, the fixed-dimension chunk-major
  volume. Moved here from `ws::gameplay` in T2.1 as-is; it is now
  superseded by `chunk_directory.hpp` for the voxel app, and stays only
  until the `ws::gameplay` alias's removal release (see Rules).
- `FORMAT.md` - the stable VXCH v1 chunk and VXRG v1 region wire contracts
  required by the voxel production plan. The block/biome-aware codec, region
  container and all file I/O remain in `apps/voxel_game`; this document does
  not add a ws API or implementation.

## Rules

- **No gameplay knowledge in the API.** No block type, mesh, persistence
  implementation or renderer concept in any header. `FORMAT.md` is the one
  documentation-only exception required by the production plan; its numeric
  IDs and codec stay owned by the consumer, not exposed as `ws::world` types.
- **Headless and pure.** Only `<cstdint>`, `<cstddef>`, `<span>`,
  `<vector>`, `<map>` and `ws/core`'s assert/result surface if needed.
  No I/O, no threads, no GPU, no time. Every function is either
  `constexpr` or a plain value operation so the tests need no harness.
- **Negative coordinates are the design case.** Any new addressing helper
  rounds toward negative infinity. The fixed world's bounds checks hide
  the difference; a streaming world does not, and a helper that is wrong
  by one chunk at x = -1 is wrong exactly where the player can walk.
- **A directory lookup never mutates.** `find` returns nullptr for an
  unloaded chunk; only `load` creates one, and only a caller that has
  decided the chunk should exist calls it. A probe that materialized a
  chunk would leak it - nothing would ever free a chunk a stray read
  conjured.
- **Iteration order is deterministic.** `ChunkDirectory` uses an ordered
  map (z-major) so `for_each` is reproducible run to run; the consumers
  walk the loaded set to build meshes, and a hash map's unspecified order
  would make the same build produce a different draw sequence. Do not
  swap it for `unordered_map` for a constant factor.
- **The revision/dirty split is deliberate.** Do not collapse them into
  one counter. A chunk edited twice before the mesher runs owes one mesh,
  not two, and only the first edit moves the revision - that is what lets
  a job discard a stale result without a second edit looking like a third.

## Dependencies

`ws::core` only. Nothing depends on this lib except `ws::gameplay` (which
keeps a one-release alias for the pre-T2.1 spelling, to be removed in the
release after T2.1 lands) and `apps/voxel_game`.

## Tests

`tests/` runs under the `world` target as a plain unit suite - no window,
no GPU, no worker threads:

- `test_coords.cpp` - the round trip `block_of` / `world_x_of` /
  `world_z_of`, and the negative cases plain division gets wrong. It
  owns `DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN` for the target.
- `test_chunk_state.cpp` - revision bump once per NEW dirty flag, none
  on re-mark or on clear, and the absent lifecycle default.
- `test_chunk_lifecycle.cpp` - the exact legal-edge table, invalid and
  self-transition refusal, reachability to/from absent, and the payload /
  in-flight predicates.
- `test_chunk_directory.cpp` - load-once/find-never-creates, unload
  destroys the payload (counted, not just forgotten), reference
  stability across growth, the pinned z-major walk, a sign-mixed bounds
  box that narrows on unload, and the empty directory's default box.
- `test_chunked_grid3d.cpp` - the moved storage suite (chunk seams,
  out-of-range refusal, chunk spans aliasing the same cells).