# T2.5 — chunk layout and D5

Date: 2026-12-08

Status: implementation, measurements and automated verification complete; target-GPU acceptance remains open.

## Decision

D5 is a **128-block-high world stored as horizontal 16×16 columns split into
two independently addressed 16×64×16 sections**.

Generation, future saving and eviction stay horizontal-column operations.
Block lookup, mesh jobs, GPU mesh identity, culling, alpha ordering and edit
propagation use signed vertical section addresses. The public `ws::world`
coordinate/storage API remains unchanged; section identity is app-private.

The choice is based on equal-volume Release measurements, not on a taller
layout being more general. Two 64-high sections tie a 128-high monolith's
visible draws while reducing worst-section mesh latency and avoiding an
entire-column remesh for an upper edit. Smaller sections improve job
granularity further but increase records and draw submission.

## Implementation

- `chunk_layout.hpp` centralizes section dimensions, world height, vertical
  section count, signed floor-based `section_of`, section-major indexing and
  shared constants.
- `chunk_mesher.hpp` is the one generalized greedy mesher used by production
  and the benchmark. Vertical origins preserve the game→render transform;
  there is no benchmark-only meshing algorithm.
- `World` stores both sections in each horizontal column. A section snapshot
  carries a one-cell halo on all three axes and reads the actual neighboring
  vertical section, preventing false faces at Y=63/64.
- `AsyncChunkMesher` job identity is `SectionCoord`. Queue bounds, priorities,
  cooperative cancellation, revisions, newest-wins and stale-result rejection
  remain in force independently for each section.
- Per-column dirty/meshing section masks let upper and lower jobs coexist.
  The column remains in `meshing` while either job is active, returns to
  `dirty` when any section is still dirty, and otherwise becomes resident.
- GPU replacement and unload match section Y. A new upper-section mesh never
  removes the lower section's mesh. Frustum bounds and alpha sorting include
  section Y.
- Mining/placement propagate dirty work across Y=63/64 as well as horizontal
  boundaries. Invalid vertical sections are not requested.
- Production sampled volume height is 128. Sampled terrain's maximum height
  remains 56; the additional height is construction/content headroom, not a
  claim that terrain was raised.
- `kGeneratorVersion` deliberately remains 1. Persistence has not landed and
  T2.6 owns staged/versioned generation; this task does not pretend to migrate
  a save format that does not exist.
- The explicit PNG importer remains bounded at 256×256×64. It fills imported
  columns' upper sections with air and is not conflated with normal 128-high
  production streaming.

## Equal-volume layout benchmark

### Protocol

```powershell
cmake --build --preset release --target voxel_chunk_layout_bench voxel_game
& build\release\bin\voxel_chunk_layout_bench.exe 4 1> build\release\voxel-t25-chunk-layout-release.log
```

- Release/MSVC; four rounds with rotated layout order.
- Production seed `0xC0FFEE`; one sampled 64×64×128 source centered at game
  origin; every layout partitions the same 524,288 block cells.
- Fixed camera derived from the sampled central surface, 70° vertical FOV,
  1920×1080 aspect, near 0.03 and far 260.
- Same generalized production greedy mesher, atlas material policy and
  frustum test for all candidates.
- Automatic surface-area equality assertion passed for all 16 measurements:
  `resident_blocks=524288`, `surface_area=18745.000`.
- Raw output: ignored `build/release/voxel-t25-chunk-layout-release.log`.

### Results (median of four rotated rounds)

| Layout | Sections | Resident bytes | Generation ms | Mesh ms | Max section mesh ms | CPU staging ms | Upload bytes | Vertices | Indices | Draws | Visible draws |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 16×16×16 | 128 | 537,600 | 5.546 | 92.734 | 2.618 | 0.503 | 835,544 | 21,988 | 32,982 | 121 | 71 |
| 16×32×16 | 64 | 535,040 | 5.887 | 92.837 | 3.840 | 0.456 | 833,568 | 21,936 | 32,904 | 99 | 60 |
| **16×64×16** | **32** | **533,760** | **5.572** | **95.154** | **5.270** | **0.452** | **833,264** | **21,928** | **32,892** | **79** | **48** |
| 16×128×16 | 16 | 533,120 | 5.572 | 99.452 | 8.472 | 0.442 | 833,264 | 21,928 | 32,892 | 79 | 48 |

| Layout | CPU visibility p50 ms | p95 ms | p99 ms |
|---|---:|---:|---:|
| 16×16×16 | 0.00755 | 0.00840 | 0.01030 |
| 16×32×16 | 0.00435 | 0.00445 | 0.00540 |
| 16×64×16 | 0.00210 | 0.00215 | 0.00245 |
| 16×128×16 | 0.00130 | 0.00130 | 0.00240 |

`generation_ms` measures section-storage construction from the already sampled
common source; shared source sampling is not attributed to a candidate.
`upload_staging_ms` is CPU staging. `cpu_visibility_*` is the culling and
submission-loop cost, **not frame time**. Resident bytes are this harness's CPU
records/block capacities plus column metadata, not total process or GPU memory.

### Why 64-high sections

- 79 total/48 visible draws versus 121/71 for 16³ and 99/60 for 16×32×16.
- Same visible draw count as 16×128×16, but median total mesh 95.154 versus
  99.452 ms and worst-section mesh 5.270 versus 8.472 ms.
- Only 640 more resident bytes than 16×128×16 in this sample.
- Vertical dirty/remesh granularity avoids rebuilding the whole 128-high
  column for an upper edit. Two jobs per column have a measured startup cost,
  recorded below.

## Fixed-camera regression (separate protocol)

The existing T0.3 scale protocol was run three times in Release at distance 64
on the AMD Radeon R7 200 reference:

```powershell
$env:WS_VOXEL_BENCH='23'
$env:WS_VOXEL_BENCH_MODE='scale'
$env:WS_VOXEL_BENCH_VSYNC='0'
$env:WS_VOXEL_BENCH_DISTANCE='64'
& build\release\bin\voxel_game.exe 1> run.txt 2> run.stderr.txt
# Repeat for r0, r1, r2; seed 0xC0FFEE, 1280×720, shadows off.
```

Median of three runs; `before` is the stored three-run post-T1.2/T1.3 record:

| Build | Generation ms | Startup mesh ms | Upload ms | Update p50/p95/p99 ms | Wall p50/p95/p99 ms | GPU p50/p95/p99 ms |
|---|---:|---:|---:|---|---|---|
| Before T2.5 | 636.49 | 1,065.41 | 100.92 | 0.241 / 0.574 / 1.010 | 1.175 / 2.856 / 5.258 | 0.882 / 0.888 / 0.892 |
| T2.5 | 527.46 | 1,879.88 | 87.76 | 0.302 / 0.568 / 1.504 | 1.132 / 2.647 / 4.030 | 0.882 / 0.888 / 0.892 |

Visible chunks (34), visible draws (167), triangles (16,252) and upload bytes
(10,590,144) were unchanged. Mesh records fell from 1,518 to 911. Startup
meshing's median rose **76.4%**, the explicit cost of two vertical halo
snapshots/jobs per legacy column. Generation fell 17.1%, upload 13.0%, update
p95 1.0% and wall p95 7.3%; the established same-build noise band is large, so
those improvements are not generalized beyond this capture. The raw T2.5 runs
are ignored under `build/release/`; the derived record is committed at
`benchmark-results/voxel-baseline/hardware-windows-scale-distance-64-t25.txt`.

This is the legacy 64-high benchmark scene, not the equal-volume production
comparison above. The Radeon reference and llvmpipe do not certify the target.
No target-GPU p95 ≤16.7 ms, p99 ≤25 ms, ≥16-chunk 60 FPS or no->50 ms hitch
acceptance is claimed.

## Tests and verification

Focused suites (3/3 passed, 79.85 s):

```powershell
ctest --preset debug -R 'voxel_(logic|production_terrain|chunk_layout)' --output-on-failure
```

Complete voxel tests: **141/141 passed, 305.79 s**. Complete Debug build passed.
Release `voxel_chunk_layout_bench` and `voxel_game` built successfully.

Final complete workspace verification:

```powershell
. .\tools\dev-shell.ps1
ctest --preset debug --output-on-failure 1> build\debug\voxel-t25-full-ctest.txt
```

Result: **2459/2459 passed; 0 failed; 662.16 s**. `check_deps` passed in
7.85 s. No test was skipped or treated as GPU acceptance.

New/extended headless coverage includes:

- signed vertical floor division and local indexing;
- vertical halo occlusion and exposed seam area;
- section origin/game→render transform;
- real `World` reads/snapshots/meshes across Y=63/64;
- independent upper/lower dirty masks;
- independent upper/lower async jobs and upper-only unload;
- world-height writes: Y=64 valid, Y=128 and Y=-1 refused;
- T2.4 production canonical-region/shared-edge/determinism comparisons at
  128 height and direct streaming beyond the old PNG footprint.

## Documentation

Updated `docs/VOXEL_GAME_PRODUCTION_PLAN.md` (D5/current state/T2.5),
`apps/voxel_game/ARCHITECTURE.md` (ownership, lifecycle and measurements),
`apps/voxel_game/VOXEL_ENGINE_ROADMAP.md`, `apps/voxel_game/README.md` and
`apps/CLAUDE.md`. Added the derived fixed-camera regression record and this
report.

## Open follow-ups

- T2.6 owns staged generation, content tables and explicit generator/content
  version policy.
- Phase 2 still needs T2.7's 5×5/20-order/multi-worker determinism gate and
  T2.8's sampler spawn/boundary/ten-minute-walk evidence.
- Actual target-GPU frame percentiles, long-running streaming/hitch acceptance
  and the external platform/device matrix remain open.
- No gameplay persistence, public API migration, public telemetry, relay or
  release action was introduced.
