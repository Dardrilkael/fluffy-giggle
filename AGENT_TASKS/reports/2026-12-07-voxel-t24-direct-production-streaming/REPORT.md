# T2.4 - direct production streaming from WorldSampler regions

Date: 2026-12-07
Task: `docs/VOXEL_GAME_PRODUCTION_PLAN.md` Phase 2, T2.4.

## What changed

### One reusable hydrology initialization per sampler/plan

`WorldSampler` now owns private shared cache state containing a `std::once_flag`
and the baseline/eroded whole-plan hydrology grids. `generate_rgba_region()`
initializes them through `std::call_once`, then only reads the published grids.
Copied samplers share their plan's cache; separate plans do not. Failed
initialization retains `call_once`'s retry behavior. Existing public sampler
signatures are unchanged.

The production plan is 4096x4096 at routing scale 8: 512x512 = 262,144 routing
cells, below the existing one-million-cell limit. This removes repeated
whole-plan hydrology work from each 16x16 chunk request; it does not make the
production world unlimited.

### Direct typed-region chunk generation

The app-owned `terrain_world_profile.hpp` centralizes the finite plan,
generator identity/version and the one translation between signed game X/Z
`[-2048,2047]` and nonnegative sampler coordinates. `terrain_mapping.hpp`
shares strict material/biome/voxel conversion between bounded import and direct
production generation.

`ProductionTerrainGenerator` holds a `shared_ptr<const WorldSampler>` and
returns an owned `Result<Chunk>`. It samples exactly one 16x16 typed region,
reconstructs its voxel volume and converts it without accessing `World`, the
renderer, GUI or PNG files. It validates dimensions and metadata, checks
cancellation and marks generated terrain mesh-dirty rather than save-dirty.

`ChunkStreamer::reset_generator()` joins displaced work before replacing the
generator and optional finite-admission predicate. Out-of-plan requests are
never submitted. A terminal Result whose address is no longer admitted is
discarded once, not counted as a failure and immediately retried.

### Normal Play is independent of PNG preview/import

Play creates the selected seed's production sampler and pre-warms it with a
small typed region on the loading worker. It performs no PNG diagnostics,
encoding, decoding or file output. After pre-warm, the owner thread resets the
old renderer/world, installs direct bounded streaming and keeps focus at the
spawn area until the spawn chunk is resident. It does not import a map or
synchronously rebuild every mesh.

The optional PNG action exports a centered 256x256 preview from the same
4096x4096 plan at sampler origin `(1920,1920)`, signed game origin
`(-128,-128)`. Its metadata/manifest record seed, plan extent, region origin
and generator identity/version. Strict sidecar parsing accepts legacy files;
when any generated-world identity key is present, the complete valid identity
is required. PNG import and `WS_VOXEL_TERRAIN_*` remain explicit bounded
developer paths. Legacy procedural generation remains isolated to
compatibility tests and benchmarks.

## Tests

The new production suite covers:

- exact block, biome and feature-field equality between four independently
  generated chunks and one canonical typed region, including shared edges;
- finite-plan refusal at every boundary and already-cancelled generation;
- generation independence from an existing mutated `World`;
- streamed generation at signed coordinates beyond the retired 256x256 PNG
  footprint;
- a terminal Result becoming out-of-plan before integration: one request, one
  discard, zero failures and no resubmission over later updates;
- finite admission at the southeast corner: four fully contained requests,
  no out-of-plan submissions or failures.

Existing sampler tests cover shared cached/concurrent copied-sampler region
identity. Metadata tests cover full generated-world identity round trips and
rejection of partial identity. Menu/session tests prove Play is available
without a preview but remains disabled while generation is in progress.

## Focused commands and results

Run with the MSVC environment loaded through `tools/dev-shell.ps1`:

```powershell
cmake --build --preset debug --target test_voxel_production_terrain
.\build\debug\bin\test_voxel_production_terrain.exe --no-skip --success=false
```

Final focused result after adding the terminal-admission regression:

```text
test cases: 6 | 6 passed | 0 failed | 0 skipped
assertions: 134201 | 134201 passed | 0 failed
```

The final run reported:

```text
production 32x32 cold region + hydrology pre-warm: 37951.3 ms
four warm chunks + byte comparisons: 69.9922 ms; average 17.498 ms
```

An earlier five-case run of the same generation/equality workload measured
36,981.2 ms cold pre-warm and 72.3832 ms for four warm chunks plus exhaustive
byte comparisons (18.0958 ms/chunk including comparison overhead). These are
Debug CPU measurements on this machine, not a stable benchmark distribution.

Other focused verification during the task:

- `test_rgba_terrain_core`: 37/37 cases passed in the focused run.
- `test_voxel_session`: 13/13 cases passed.
- `voxel_game`: linked successfully after one transient `LNK1104` file-access
  failure; no process remained running and the unchanged retry succeeded.

## Full workspace verification

```powershell
cmake --build --preset debug
ctest --preset debug --output-on-failure
```

Final result:

```text
100% tests passed, 0 tests failed out of 2451
Total Test time (real) = 618.39 sec
```

`check_deps` was test 1 and passed. All six discovered production cases and
the aggregate production binary passed inside the full suite. The discovered
cases run as separate processes, so each case that requests production terrain
pays its own cold process-local hydrology initialization; the focused single-
binary run above shares one pre-warm across its cases.

`git diff --check` reported no whitespace errors (only the host's LF-to-CRLF
conversion warnings).

## Measurements and remaining acceptance

Cold pre-warm is intentionally asynchronous because the Debug 4096x4096 plan
cost is roughly 37 seconds. Warm direct chunk generation does not repeat that
whole-plan initialization and performs no PNG work. The measured warm times
include test-side exhaustive comparisons and are not mesh, upload or frame
costs.

No Release fixed-camera benchmark, ten-minute walk, target-GPU frame-time
capture or long-running memory soak was performed. The declared 1080p target
GPU, 60 FPS, p95 <=16.7 ms, p99 <=25 ms and no >50 ms load/save/mesh hitch
acceptance remains open. T2.8 still owns safe spawn search and boundary
movement behavior; T2.7 still owns the full twenty-order/thread-count byte
acceptance matrix.

Larger globally routed/eroded worlds require cached regional flow graphs and
priority-flood basin filling. The current 4096x4096 finite plan must not be
described as unlimited hydrology.

## Documentation and files

Updated the production plan, voxel README/architecture/roadmap, app and terrain
library guidance, and the terrain library roadmap. Added the direct production
generator/mapping/tests and this report; changed the sampler cache, streamer
admission, loader/menu/session composition and generated-world metadata.

Unrelated untracked `apps/voxel_game/textures.rar` and `test_terrain_gen.cpp`
were not read, staged or committed.

## Follow-ups

- T2.5: measure and choose the chunk layout and world height.
- T2.6: staged, versioned voxel generation and cross-chunk structures.
- T2.7: expanded deterministic order/thread-count acceptance.
- T2.8: direct-sampler safe spawn and finite-boundary movement safety.
- Complete Phase 2's ten-minute walking and target frame-time acceptance.
