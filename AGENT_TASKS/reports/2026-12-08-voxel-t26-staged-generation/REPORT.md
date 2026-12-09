# T2.6 — staged, versioned production generation

Date: 2026-12-08

Status: implementation and automated acceptance complete; the full Phase 2 walking/performance gate remains open.

## Delivered

`ProductionTerrainGenerator` now runs one explicit ordered pipeline:

1. sampled terrain and climate;
2. biome surface;
3. caves;
4. ores;
5. decorations and structures;
6. fluid fill.

`generate_to(address, pass)` stops after the requested pass for headless inspection. The normal `generate()` entry runs through fluid fill. Both return owned `Result<Chunk>` values and retain the existing worker boundary: no `World`, PNG, renderer, GUI or diagnostics access.

### Sampled-column cache and halo

- One typed `WorldSampler` region is validated and collapsed into a `SampledField`: surface height/block, highest source-water cell, biome and feature flags per column.
- All passes and decoration-support queries reuse that field. The sampler volume is not retained or repeatedly scanned by later passes.
- The normal interior request is the 16×16 result chunk plus a seven-cell halo, 30×30 columns total. Requests clip only at the finite production-plan boundary.
- `production_content.hpp` derives the halo as the maximum decoration horizontal radius **plus support radius**, with a one-column minimum for surface work. This covers an off-chunk anchor whose support footprint extends beyond its geometry.

### Content rules and deterministic features

- Compiled ore rows encode host block, Y range, scarcity, horizontal/vertical field scales, pocket/vein shape and seed offset.
- Cave and ore noise uses absolute game coordinates; ores replace only their declared host.
- Decoration rows encode kind, region-column placement, region size, density, geometry/support/vertical radii, surface-Y limits, biome mask, support blocks and seed offset.
- Region-seeded trees, ruins and villages are accepted from the sampled field and sorted by global Z, X, then rule index.
- Generation performs a complete primary sweep (trunks, floors and posts) before the secondary sweep (crowns, walls and roofs).
- Every write is clipped to the result chunk and vertical bounds. Neighboring jobs independently derive the same shared features; no cross-chunk mutable feature state exists.
- `feature_sites()` exposes the same accepted, ordered sites for tests and the later T2.8 spawn probe.
- Fluid fill is last and replaces only air above the sampled surface through the source-water level, so it cannot erase decoration solids.
- Cancellation is checked before work, after sampling, between passes, and at column/region/feature boundaries. Initial generation returns mesh-work state in `kGenerating`, with no save-dirty flag.

### Version identity and metadata

Generated chunks and preview exports now carry:

- generator identity: `ws.voxel.world-sampler`;
- generator version: **2**, the first staged production pipeline;
- content version: **1**, the initial compiled ore/decoration tables.

Algorithm/shape changes advance the generator version; compiled content changes advance the content version. Phase 3 must persist and migrate the pair. This task does not claim an already implemented save format or migration policy.

The optional preview's `maps.json` and `.rgba-terrain` sidecar emit both versions. `ws::rgba_terrain_core`'s strict sidecar parser recognizes and validates nonzero `content_version` as part of generated-world identity but deliberately does not store game-content policy in `TerrainMetadata`. Unknown keys, malformed integers, zero versions and incomplete identity groups remain errors. No reusable public signature was widened.

## Measurement

Command:

```powershell
. .\tools\dev-shell.ps1
cmake --build --preset release --target voxel_production_terrain_bench
& build\release\bin\voxel_production_terrain_bench.exe 5
```

Protocol: seed `0xC0FFEE`, signed chunk addresses X/Z `[-1,1]`, nine chunks, five rounds per cumulative pass, world height 128. Every pass timing includes typed halo sampling and all preceding passes. The first cold base-terrain request includes whole-plan hydrology/erosion initialization; subsequent requests use the shared warm plan. Byte comparison is measured separately and is not included in generation percentiles.

**Configuration caveat:** the executable and Ninja rules label this build `Release`, but the current workspace cache has `CMAKE_CXX_FLAGS_RELEASE:STRING=` and the benchmark compile rule contains no `/O2` and no `NDEBUG`. The actual flags are:

```text
-std:c++20 -MD /W4 /permissive- /utf-8 /Zc:__cplusplus /EHsc /wd4324 /w44062 /WX
```

These are therefore configuration-labelled regression measurements from the existing host preset, **not optimized-build or target-performance claims**. The cache/preset was not silently changed.

### Initialization and base sampling

| Measurement | ms |
|---|---:|
| Sampler construction | 0.056 |
| Cold hydrology + first sampled-terrain chunk | 20,943.141 |
| Warm sampled-terrain chunk at the same address | 33.227 |

Cold and warm base chunks matched, including blocks, metadata, lifecycle/revision/dirty state and version fields.

### Cumulative pass timings

Each row has 45 samples (nine chunks × five rounds). `block_bytes_per_round` is the dense block capacity of all nine returned chunks, 294,912 bytes; it is not total process, sampler-cache or GPU memory.

| Final pass | p50 ms | p95 ms | p99 ms |
|---|---:|---:|---:|
| sampled terrain | 32.989 | 33.348 | 33.596 |
| biome surface | 32.983 | 33.749 | 33.848 |
| caves | 34.538 | 35.657 | 36.363 |
| ores | 36.160 | 38.547 | 39.308 |
| decorations | 36.000 | 38.282 | 38.562 |
| fluid fill | 35.820 | 39.569 | 78.746 |

Four repeated final-generation rounds were compared against the canonical first round: **36/36 chunks identical**. Comparison took 3.029 ms total, 0.084153 ms per chunk on average. This harness comparison covers coordinate, both versions, block bytes, biome/feature metadata, revision, dirty flags and lifecycle.

This is a CPU generation microbenchmark, not a frame-time measurement. The existing fixed-camera scale scene still uses the legacy generator and does not exercise this production pipeline, so no GPU/frame improvement is inferred and no T2.5 baseline percentage is claimed. T2.7 owns the larger 5×5/20-order/multi-worker determinism matrix; T2.8 owns walking, spawn/boundary and streaming-hitch acceptance.

## Automated verification

Focused development verification covered production generation, bounded import and reusable RGBA metadata. The consolidated focused CTest run passed **7/7 tests in 290.23 s**. A separate focused production run also reported **47/47 passing**.

Coverage added or extended includes:

- each pass's incremental behavior and canonical terrain preservation;
- ores restricted to declared hosts and fluids restricted to air;
- accepted feature ordering and support rules;
- structures touching all four borders and shared corners;
- forward/reverse generation byte identity over a signed 3×3 area;
- negative coordinates, finite-plan edges, cancellation and no accidental save-dirty marking;
- generator/content versions on chunks and preview metadata;
- strict sidecar parsing, including nonzero content version, malformed values and unknown-key rejection;
- existing direct streaming, shared sampler and import behavior at the T2.5 layout.

Final complete Debug gate:

```powershell
. .\tools\dev-shell.ps1
cmake --build --preset debug
ctest --preset debug --output-on-failure 1> build\debug\voxel-t26-full-ctest.txt
```

Result: **2460/2460 tests passed; 0 failed; 865.98 s**. `check_deps` passed in 14.82 s. No test failure was waived or treated as GPU acceptance. The complete Debug build and the Release benchmark target both built successfully after the final configuration-label change.

## Documentation and scope

Updated the production-plan T2.6 entry, voxel architecture/roadmap/README, `apps/CLAUDE.md`, and the reusable terrain library's metadata invariant. Added the opt-in `voxel_production_terrain_bench` target and this report.

No third-party dependency, reusable terrain API signature, public telemetry, relay or release action was introduced. `apps/voxel_game/textures.rar` and `test_terrain_gen.cpp` remain untouched and uncommitted.

## Open follow-ups

- T2.7: canonical 5×5 generation in 20 seeded request orders with 1, 2, 4 and default workers, including copied samplers, eviction/reload, cancellation/retry and concurrency.
- T2.8: sampler-based safe spawn, loading/collision boundaries and the scripted ten-minute walk with memory/queue/frame evidence.
- Phase 3: persistence and explicit generator/content migration policy.
- Full Phase 2 acceptance still requires bounded walking memory, seam/stall checks and target-GPU frame percentiles. No such acceptance is claimed here.
