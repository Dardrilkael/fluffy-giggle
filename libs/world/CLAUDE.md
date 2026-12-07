# ws::world - CLAUDE.md

## What this lib is

The generic world-storage vocabulary: what a chunk address IS, and what a
store owning chunks owes its readers. It holds no gameplay rule and knows
nothing about blocks, terrain, rendering or saving - those are the
consumers (`apps/voxel_game`, `ws::gameplay`).

It exists because the voxel game outgrew a fixed world. Everything here is
written for the streaming world the plan's Phase 2 builds on top of it:
chunk addresses that go negative, revisions an async mesher can coalesce
on, dirty flags that say WHICH pass still owes work.

Header-only. INTERFACE target, no `.cpp` files.

## Contents

- `coords.hpp` - `ChunkCoord` / `BlockCoord` and the floor-division
  helpers around them (`floor_div`, `floor_mod`, `chunk_of`, `block_of`,
  `world_x_of`, `world_z_of`). Everything downstream uses these instead of
  raw `/` and `%`: C++ truncates toward zero, so `(-1) / 16 == 0` would
  put a block at world x = -1 in chunk 0 at local x = -15, outside that
  chunk's own span.
- `chunk_state.hpp` - `DirtyFlag` + `ChunkState` (revision, dirty flags).
  The revision answers "did the content move underneath a job that read
  it?"; the flags answer "which pass still has to run?".
- `chunked_grid3d.hpp` - `ChunkedGrid3D`, the fixed-dimension chunk-major
  volume. Moved here from `ws::gameplay` in T2.1 as-is; it is what the
  current fixed 256x256 world still uses.

## Rules

- **No gameplay knowledge.** No block type, no mesh, no persistence
  format, no renderer concept. If a change needs one of those it belongs
  in the consumer, not here.
- **Headless and pure.** Only `<cstdint>`, `<cstddef>`, `<span>`,
  `<vector>` and `ws/core`'s assert/result surface if needed. No I/O, no
  threads, no GPU, no time. Every function is either `constexpr` or a
  plain value operation so the tests need no harness.
- **Negative coordinates are the design case.** Any new addressing helper
  rounds toward negative infinity. The fixed world's bounds checks hide
  the difference; a streaming world does not, and a helper that is wrong
  by one chunk at x = -1 is wrong exactly where the player can walk.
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
  on re-mark or on clear.
- `test_chunked_grid3d.cpp` - the moved storage suite (chunk seams,
  out-of-range refusal, chunk spans aliasing the same cells).