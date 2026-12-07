# T2.3 - chunk lifecycle and shared job streaming

Date: 2026-12-07
Task: `docs/VOXEL_GAME_PRODUCTION_PLAN.md` Phase 2, T2.3.

## What changed

### Generic lifecycle in `ws::world`

`chunk_lifecycle.hpp` defines the nine public states and one exact legal-edge
table:

`absent -> requested -> generating -> resident -> dirty -> meshing ->
ready_to_upload -> saving -> evictable`.

Cancellation/failure, re-meshing, saving completion and eviction edges are
explicit. Illegal and self transitions leave the state unchanged. Saving has
no direct edge to eviction, because the last unsaved cell copy cannot vanish
while persistence is in flight. `ChunkState` now carries this lifecycle beside
its revision and dirty flags; the three facts remain separate.

The lib remains header-only, deterministic, core-only and gameplay-agnostic.
It owns transition legality, not terrain, mesh, renderer or persistence
policy.

### Bounded streaming on `ws::jobs`

The app-owned `ChunkStreamer` runs entirely on the owner thread except for its
injected generator. Each update:

1. requests cooperative cancellation outside the keep band;
2. integrates a bounded number of terminal Results;
3. admits nearest-first missing chunks with distance-based priorities;
4. evicts a bounded number of farthest eligible chunks.

The default budgets are two requests, two Result integrations and two unloads
per update, with at most 16 generation jobs in flight. View/keep radii use
Chebyshev chunk distance. Negative focus positions are floored before chunk
decomposition, so x = -0.2 belongs to chunk -1.

Generated chunks own their cells until owner-thread adoption. Workers never
touch `World`, the renderer or GUI state. A late Result cannot overwrite an
already loaded chunk, and Results outside the keep band are discarded.
Adopted terrain owes a mesh but is not marked as a player edit for saving.
Unsaved chunks and chunks in `saving` are retained outside the keep band.
Before directory erasure, the unload callback cancels/reclaims meshing and
retires that address's GPU meshes.

### Independent, deterministic legacy generation

`World::generate_chunk(address, seed, cancel)` generates one chunk without a
`World` instance. It shares the legacy generator's terrain calculations and
uses a two-cell tree halo, global z/x feature order, trunk-before-crown
phases and owned-cell-only writes. Independently generated neighbors therefore
agree across tree seams regardless of completion order.

This path is enabled only for the legacy/benchmark procedural world. The
whole-PNG `WorldSampler` pipeline remains authoritative for normal gameplay;
PNG gameplay still loads its 256x256 seed region and is not silently replaced
with legacy procedural terrain. Direct sampler regions are T2.4.

### Mesher migration and lifecycle integration

`AsyncChunkMesher` no longer owns a private thread, condition variable or
custom queue. It submits immutable chunk-plus-halo snapshots to the same
`ws::jobs::JobSystem` as generation, with distance-based priority bands,
cooperative cancellation and one newest-wins job per address. Packed job keys
are deliberately unused: arbitrary signed chunk addresses cannot be compressed
into a nonzero 64-bit key without a collision policy.

The renderer admits a bounded nearest-first dirty set, consumes every terminal
job state, and restores `dirty` after failure, cancellation, displacement or a
content-stale Result. Only a current successful upload advances
`meshing -> ready_to_upload -> resident`. Upload failure keeps the previous
complete GPU chunk and leaves the address dirty. Unload reclaims both the
mesher's address bookkeeping and every GPU mesh; shutdown joins owned handles
before the shared pool is destroyed.

## Tests

New coverage includes:

- six `ws::world` lifecycle cases: descriptions, the exact 21-edge table,
  invalid/self transitions, mutation only across legal edges, reachability
  to/from absent, and payload/in-flight predicates;
- nine headless streaming cases: negative focus and bounded nearest-first
  admission, cancellation/retry, farthest-first bounded eviction and callback
  order, unsaved retention, late-Result refusal, adoption dirty semantics,
  failed-generation retry, independent generation across tree seams and at
  negative addresses, and already-cancelled generation;
- existing mesher tests updated for the shared pool, including address
  reclamation on unload;
- renderer/GPU fixture construction updated so the renderer joins its jobs
  before pool teardown.

## Commands and results

Run with the MSVC environment loaded through `tools/dev-shell.ps1`:

```powershell
cmake --preset debug
cmake --build --preset debug
ctest --preset debug --output-on-failure
```

Focused builds/tests were also run for `world`, `voxel_streaming`,
`voxel_session`, `voxel_logic` and `voxel_game` while developing the change.

Final full-suite result:

```text
100% tests passed, 0 tests failed out of 2442
Total Test time (real) = 398.24 sec
```

`check_deps` was test 1 and passed. The full debug build completed before this
run. `git diff --check` reported no whitespace errors (only the host's LF to
CRLF conversion warnings).

The optional `WS_VOXEL_GPU_TESTS=ON` fixture built after defining
`_CRT_SECURE_NO_WARNINGS` for its existing `getenv`/`fopen` calls. At runtime
it reported `no Vulkan device / headless surface - skipped` and executed zero
assertions. This is not rendered-frame or pixel acceptance.

## Measurements and remaining acceptance

No before/after benchmark capture and no ten-minute interactive streaming run
were performed. No performance-regression or smooth-streaming claim is made.
Phase 2's complete walking/frame-time acceptance remains open.

The `saving` state and unsaved-retention contract are present, but actual
chunk persistence belongs to Phase 3. Mesher priorities are assigned at
submission; the shared pool's three priority bands replace the old private
queue's dequeue-time scan. T2.7 still needs the broader twenty-order /
thread-count byte-determinism acceptance matrix.

## Documentation and files

Updated the production plan, voxel engine roadmap, voxel README/architecture,
root and `libs/world` CLAUDE files. New implementation/test files are
`chunk_lifecycle.hpp`, `test_chunk_lifecycle.cpp`, `chunk_streamer.hpp/.cpp`
and `test_chunk_streamer.cpp`. Existing world, mesher, renderer, app-composition,
CMake and test files carry the integration changes.

Unrelated untracked `apps/voxel_game/textures.rar` and `test_terrain_gen.cpp`
were not read, staged or committed.

## Follow-ups

- T2.4: direct `WorldSampler` regions for production streaming.
- T2.5: chunk-layout benchmark and decision.
- T2.6: staged generation.
- T2.7: expanded order/thread-count byte determinism.
- T2.8: spawn and boundary behavior.
- Complete the Phase 2 ten-minute walking and frame-time acceptance run.
- Remove the one-release `ws::gameplay::ChunkedGrid3D` alias at its scheduled
  compatibility boundary.
