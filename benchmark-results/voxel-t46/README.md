# T4.6 — measured culling

This directory records the final T4.6 comparisons against the AO-aware T4.5
renderer. The implementation adds worker-derived section connectivity and an
owner-thread flood for enclosed scenes; it does not add indirect draws.

## Protocol and accepted evidence

All accepted captures came from the same final stable-metadata-link Release
executable. They use seed `0xC0FFEE` (`12648430`), the fixed benchmark camera,
the compatibility world, shadows off, immediate presentation/vsync off, and a
requested 1920×1080 window (actual framebuffer 1920×1061). Standard captures
are 23 seconds (3 warm-up + 20 measured); settled captures are 83 seconds
(3 warm-up + 80 measured). Each accepted group contains three runs at each
listed distance.

Reference host: Windows 10 Home 19045, Intel i3-9100F, AMD Radeon R7 200
Series, driver `27.20.1034.6`. This is regression evidence only, not execution
on the declared 2020-or-newer 6 GB GTX 1660 / RX 5600-class target.

| Summary | Scene / policy | Duration | Distances |
|---|---|---:|---|
| `pointer-terrain-auto-summary.json` | terrain / automatic | 23 s | 128, 256, 512 |
| `pointer-sealed-off-summary.json` | sealed room / occlusion off | 23 s | 128, 256, 512 |
| `pointer-sealed-auto-summary.json` | sealed room / automatic | 23 s | 128, 256, 512 |
| `pointer-settled-terrain-auto-summary.json` | terrain / automatic | 83 s | 512 |
| `pointer-settled-sealed-off-summary.json` | sealed room / occlusion off | 83 s | 512 |
| `pointer-settled-sealed-auto-summary.json` | sealed room / automatic | 83 s | 512 |

The raw captures are under the matching directories. `compare.py` derives the
percentage tables below from those JSON summaries and the T4.5 summaries.
Capture commands have this form:

```powershell
apps/voxel_game/benchmarks/capture_scale.ps1 `
  -Distances 128,256,512 -Runs 3 -Occlusion auto -Scene terrain `
  -OutputDirectory benchmark-results/voxel-t46/pointer-terrain-auto
python apps/voxel_game/benchmarks/summarize_scale.py `
  benchmark-results/voxel-t46/pointer-terrain-auto `
  benchmark-results/voxel-t46/pointer-terrain-auto-summary.json
```

For settled groups, use `-Distances 512 -Seconds 83` and the corresponding
`-Scene sealed -Occlusion off|auto` arguments. The capture script preserves
and restores `WS_VOXEL_OCCLUSION` and `WS_VOXEL_BENCH_SCENE`.

## What actually ran

The benchmark logs and appended CSV fields verify the policy, rather than
inferring it from the requested configuration:

- Every terrain capture ends in `exposed` (`occlusion_status=1`): automatic
  mode skips the flood and retains frustum-only visibility.
- Every sealed-off capture ends in `disabled` (4).
- Every sealed-auto capture ends in `complete` (0), visits one section and
  submits one draw / 460 triangles. At standard 128/256 it culls 103/361
  frustum-visible sections; settled 512 culls 1,340.
- The sealed fixture fills section `{8,0,8}` with stone and carves a 3×3×3
  room around `{136,32,136}`, away from section boundaries. The rest of the
  compatibility world remains resident, so the culling removes real geometry.
- The GPU test separately proves byte-identical occlusion-off/on room pixels,
  and exact restoration of frustum-only pixels, draws and visible sections
  when a reached neighbor becomes pending.

Worker metadata is built from the same immutable snapshot as the mesh. A
successful upload commits the geometry, map-owned metadata and each mesh's
stable link together. Failed uploads preserve the previous complete set;
unload retires mesh links before erasing their metadata nodes.

## Geometry and policy results

Medians of three runs:

| Capture | Distance | Draws | Triangles | Visible sections | Mesh records |
|---|---:|---:|---:|---:|---:|
| T4.5 terrain | 128 | 217 | 122,636 | 99 | 600 |
| T4.6 terrain auto | 128 | 217 | 122,636 | 99 | 600 |
| T4.5 terrain | 256 | 744 | 371,772 | 352 | 2,280 |
| T4.6 terrain auto | 256 | 744 | 371,366 | 352 | 2,280 |
| T4.5 terrain transient | 512 | 2,347 | 1,198,992 | 1,141 | 7,314 |
| T4.6 terrain auto transient | 512 | 1,940 | 996,124 | 949 | 5,956 |
| Sealed off | 128 | 226 | 128,934 | 104 | 599 |
| Sealed auto | 128 | 1 | 460 | 1 | 599 |
| Sealed off | 256 | 765 | 382,652 | 362 | 2,279 |
| Sealed auto | 256 | 1 | 460 | 1 | 2,279 |
| Sealed off transient | 512 | 1,994 | 1,034,438 | 976 | 6,277 |
| Sealed auto transient | 512 | 1 | 460 | 1 | 6,474 |
| T4.5 settled terrain | 512 | 2,740 | 1,404,392 | 1,323 | 8,792 |
| T4.6 settled terrain auto | 512 | 2,740 | 1,404,486 | 1,323 | 8,792 |
| Settled sealed off | 512 | 2,775 | 1,428,192 | 1,341 | 8,791 |
| Settled sealed auto | 512 | 1 | 460 | 1 | 8,791 |

Standard 512 is still streaming. Its lower completed geometry is not an
occlusion saving in the exposed terrain scene, and its GPU comparison is not
an equal-work measurement. The settled groups remove that ambiguity.

## Standard p95 and p99

Values are milliseconds; deltas are T4.6 automatic versus the listed control.
Positive deltas are regressions.

### Terrain automatic versus T4.5

| Distance | Update p95 | Wall p95 | GPU p95 | Update p99 Δ | Wall p99 Δ | GPU p99 Δ |
|---:|---:|---:|---:|---:|---:|---:|
| 128 | 0.901 → 1.941 (**+115.43%**) | 4.380 → 5.462 (**+24.70%**) | 4.071 → 4.073 (+0.05%) | +70.22% | +36.33% | +0.10% |
| 256 | 6.947 → 10.653 (**+53.35%**) | 8.538 → 12.200 (**+42.89%**) | 5.221 → 5.299 (+1.49%) | +79.08% | +70.61% | +2.18% |
| 512 transient | 17.067 → 22.398 (**+31.24%**) | 18.728 → 23.897 (**+27.60%**) | 8.292 → 7.451 (-10.14%) | +41.27% | +37.21% | -8.69% |

### Sealed automatic versus sealed occlusion-off

| Distance | Update p95 | Wall p95 | GPU p95 | Update p99 Δ | Wall p99 Δ | GPU p99 Δ |
|---:|---:|---:|---:|---:|---:|---:|
| 128 | 2.243 → 1.555 (-30.67%) | 7.736 → 3.489 (-54.90%) | 4.232 → 2.132 (-49.62%) | -34.33% | -65.79% | -49.67% |
| 256 | 8.872 → 2.957 (-66.67%) | 10.356 → 3.856 (-62.77%) | 5.465 → 2.132 (-60.99%) | -31.10% | -32.77% | -61.18% |
| 512 transient | 23.955 → 26.162 (**+9.21%**) | 25.680 → 26.897 (+4.74%) | 7.892 → 4.147 (-47.45%) | +41.51% | +40.75% | -40.98% |

Thus sealed 128/256 are clear wins. Transient 512 retains an update-p95
regression and large update/wall p99 regressions even while GPU time falls.

## Settled 512 p95, p99 and tail costs

| Comparison | Update p95 | Wall p95 | GPU p95 | Update p99 Δ | Wall p99 Δ | GPU p99 Δ |
|---|---:|---:|---:|---:|---:|---:|
| Terrain auto vs T4.5 | 17.282 → 20.023 (**+15.86%**) | 19.089 → 21.938 (**+14.92%**) | 9.528 → 9.572 (+0.46%) | +62.48% | +60.62% | +0.70% |
| Sealed auto vs off | 32.040 → 30.705 (-4.17%) | 35.401 → 32.079 (-9.38%) | 9.912 → 4.147 (-58.16%) | +3.18% | -1.39% | -41.05% |

The terrain update-p95 runs span 18.150–24.796 ms and wall p95 spans
20.045–26.950 ms. Settled sealed-off update p95 spans 23.788–33.286 ms;
sealed-auto spans 22.218–34.575 ms. These wide ranges are retained in the
JSON and are reasons not to claim a uniform CPU win.

The last-five-second means separate steady enclosed rendering from the
streaming-heavy percentiles:

| Settled sealed metric | Off | Auto | Delta |
|---|---:|---:|---:|
| Update mean | 14.378 ms | 10.856 ms | -24.50% |
| Wall mean | 16.867 ms | 11.409 ms | -32.36% |
| Draw-submission mean | 2.413 ms | 0.874 ms | -63.79% |
| GPU mean | 9.816 ms | 2.132 ms | -78.28% |

Automatic mode is therefore retained for enclosed scenes because settled
wall/GPU and steady-tail costs win, and standard 128/256 win across p95. It is
not described as a universal improvement: the transient update regression,
settled p95 CPU spread and terrain regressions remain explicit.

Settled terrain startup meshing rises from 2,190.97 to 2,827.30 ms (+29.04%),
which includes the worker visibility reduction. Peak private process memory
is 1,290.5 MiB versus 1,288.99 MiB (+0.12%); this is process memory, not a
VRAM measurement. The terrain settled GPU p95 changes only +0.46%.

## Why no indirect draws were added

After the metadata-link optimization, settled terrain tail draw submission is
2.113 ms against 11.750 ms update time. Settled sealed-auto submits one draw;
its tail draw submission is 0.874 ms against 10.856 ms update time. Draw
submission is therefore not the remaining top cost in the decisive enclosed
capture. Adding GPU-driven indirect draws is not justified by these
measurements.

The stable links remove frame-loop map lookups, but the captures do not prove
that this alone caused a timing improvement. Earlier `final-*` groups used the
one-map-lookup-per-run implementation and are superseded diagnostics, not the
final evidence above.

## Rejected and incomplete captures

- The first final-labelled sealed-auto 128 run 2 stopped after measured second
  10 without percentile/done markers. It was moved to
  `rejected-incomplete-sealed-auto-128-run2`, rerun successfully, and excluded.
  Its stderr ends with `ui: main_loop returned 0`; no cause is asserted.
- The first pointer-settled terrain run 0 failed with mesh upload / queue
  submission errors and `vkQueueSubmit failed (VkResult -4)`. It is preserved
  under `rejected-device-lost-settled-terrain-auto-run0` and excluded.
- The first pointer-settled sealed-auto run 1 failed with mesh upload errors
  and `vkAcquireNextImageKHR failed (VkResult -4)`. It is preserved under
  `rejected-device-lost-settled-sealed-auto-run1`; runs 1–2 were then captured
  with `-RunOffset 1 -Runs 2`, and all three accepted runs completed.
- PowerShell frequently reported that the child process exit code was
  unavailable. Accepted runs were validated by complete percentile and
  `bench: done` output markers, not by assuming success.

These failures keep old-reference-driver extended-capture reliability open.
They do not establish a driver, shader, arena or culling root cause.

## Open acceptance

Khronos validation is unavailable on this host. Declared-target 1080p/60 FPS,
p95 ≤16.7 ms, p99 ≤25 ms, no >50 ms load/save/mesh hitch, packed-shadow
correctness, production-streamer and native gameplay review, moving/edit and
per-pass attribution, dedicated VRAM, long-soak and device-matrix evidence all
remain open. No native interactive or external acceptance is claimed.
