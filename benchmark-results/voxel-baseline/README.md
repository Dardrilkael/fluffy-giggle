# Voxel baseline benchmarks (T0.3)

Captured 2026-12-06 with the repo's scale benchmark protocol
(`apps/voxel_game/VOXEL_ENGINE_ROADMAP.md`): fixed seed, fixed camera,
`WS_VOXEL_BENCH_MODE=scale`, `WS_VOXEL_BENCH=23` (3 s warm-up + 20 s
measured), `WS_VOXEL_BENCH_VSYNC=0`, default 1280x720 window.

## Environment (the declared baseline machine)

- Debian trixie, GCC 14.2.0, Debug build (`cmake --preset linux`).
- **GPU: llvmpipe 25.0.7 (software Vulkan, LLVM 19.1.7)** under Xvfb -
  this capture host has no hardware GPU. GPU/wall numbers are therefore
  a *software-rendering* baseline: they are self-consistent for before/
  after comparisons on this same setup, and the CPU columns (generation,
  CPU meshing, CPU upload, update cost) are real CPU numbers, but they
  do NOT predict hardware-GPU frame times. The production performance
  target stays "mid-range GPU from the last ~6 years, p95 <= 16.7 ms,
  p99 <= 25 ms" (production plan section 11); a hardware-GPU baseline
  must still be re-captured on such a machine before Phase 4 gates are
  judged.

Raw per-second CSV rows, the `bench:config` line and the final
percentile lines for every run are committed beside this file.

## Hardware dev-host baseline (Windows, MSVC, Radeon R7 200) - T1.4

Captured 2026-12-06 for the T1.4 frame-time guard, on the Windows dev
host rather than the declared baseline machine:

- Windows 10 19045, MSVC 14.51.36231, **Debug build** (`cmake --preset
  debug`) - `/Od /RTC1`, so these numbers are pessimistic relative to a
  release build.
- **GPU: AMD Radeon R7 200 Series (2014-era, below the declared
  target)**. `hardware-windows-scale-distance-{64,128,256}{,-after}.txt`
  are the raw captures: `before` = `10996e02c` (pre-T1.2), `after` =
  `28a9f95ff` (T1.2/T1.3).

| dist | build | gen ms/chunk | mesh ms/chunk | upload ms | update p50/p95/p99 | wall p50/p95/p99 | gpu p50 |
|---|---|---|---|---|---|---|---|
| 64 | before | 608.4 / 2.377 | 1035.3 / 4.044 | 112.50 | .233 / .546 / 1.051 | 1.179 / 2.927 / 5.400 | 0.882 |
| 64 | after | 626.1 / 2.446 | 1065.4 / 4.162 | 100.92 | .241 / .574 / 1.010 | 1.187 / 2.856 / 5.258 | 0.882 |
| 128 | before | 633.5 / 2.475 | 1041.0 / 4.066 | 92.25 | .338 / .667 / 1.917 | 1.603 / 4.036 / 6.542 | 1.303 |
| 128 | after | 622.8 / 2.433 | 1068.4 / 4.174 | 97.42 | .347 / .662 / 2.327 | 1.606 / 3.935 / 6.577 | 1.304 |
| 256 | before | 612.6 / 2.393 | 1094.5 / 4.275 | 118.30 | .333 / .597 / 1.674 | 1.592 / 3.843 / 6.434 | 1.294 |
| 256 | after | 627.2 / 2.450 | 1034.0 / 4.039 | 98.85 | .342 / .577 / 1.695 | 1.585 / 3.739 / 5.726 | 1.294 |

Two things make these numbers usable as a dev-host guard even though the
host is below target:

- **The same-build noise band is measured, not assumed.**
  `hardware-windows-noise-distance-64.txt` holds three runs of each
  build at distance 64: the startup columns swing 4-26 % and update p95
  up to 27 % *within one build*, so the plan's 5 % rule needs this
  band before any delta is called a regression. Every cross-commit delta
  above sits inside it; the one that does not is update p50 at distance
  64 (~+3 %, a 7 us absolute change, 0.6 % of the frame).
- **GPU submission cost is bit-identical** across all six runs of both
  builds (gpu p50 0.882 / p95 0.888 / p99 0.892-0.893 ms at distance
  64), which is the strongest signal that the T1.2 split did not touch
  the render path: only `main.cpp` and `renderer.cpp` recompiled.

Absolute context: p95 2.9-4.0 ms and p99 5.3-6.6 ms at every distance,
well inside the section 11 budget (16.7 / 25 ms). At distance 64 the
frame is ~1.2 ms (~715 frames/s) of which GPU submission is 0.88 ms and
update 0.23 ms - GPU-bound, with both columns far from the budget - so
the llvmpipe table above remains the right reference for
software-rendering comparisons and this one for hardware.

Known caveat on this host: distance-256 runs occasionally die with
`VK_ERROR_DEVICE_LOST` (exit 3) after several clean runs - an old-GPU
driver flake, not deterministic and not tied to any commit. Re-run
before treating it as a regression.

## Scale benchmark (fixed scene, distances 64/128/256)

| render distance | gen ms/chunk | mesh ms/chunk | upload KB | upload ms | upload KB/ms | wall p50 | wall p95 | wall p99 | gpu p50 | gpu p95 | gpu p99 | draws | tris | meshes | chunk vis |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| 64  | 1.257 | 3.515 | 10342 | 48.15 | 214.8 | 33.771 | 57.278 | 66.762 | 30.947 | 53.590 | 62.275 | 167  | 16252 | 1518 | 34 |
| 128 | 1.219 | 3.449 | 10342 | 47.47 | 217.9 | 66.020 | 71.764 | 81.887 | 62.653 | 68.356 | 78.490 | 629 | 56774 | 1518 | 96 |
| 256 | 1.213 | 3.442 | 10342 | 46.96 | 220.2 | 65.136 | 71.907 | 79.982 | 62.215 | 68.817 | 75.629 | 629 | 56774 | 1518 | 96 |

Notes:
- Startup costs (256 chunks, 16x64x16 each): world generation ~310 ms
  (1.2 ms/chunk), CPU meshing ~881 ms (3.4 ms/chunk), upload ~47 ms /
  10.3 MB (one-time, all chunks); the steady-state rows above carry no
  mesh/upload work (no edits in scale mode: mesh_cpu_ms, upload_cpu_ms
  and mesh_jobs are 0 in every CSV row).
- Update (game-logic) CPU cost is 0.23-0.25 ms p50 / 0.29 ms p95 in all
  scale runs - the frame is dominated by software rasterization on this
  host (gpu p50 62 ms at distance >= 128).
- The draw/triangle counts do not change between 128 and 256 because the
  camera's frustum already sees the whole 256x256 world at 128
  (96 of 256 chunks visible; 1518 tile-indexed meshes, 629 draws).

## Phase benchmark (spin / still / move / edit, default distance 260)

From `phases-default-distance-260.txt` (3 s per phase, then the
remaining ~11 s in the edit phase):

| phase | wall p50 | wall p95 | wall p99 | gpu p50 | update p50 |
|---|---|---|---|---|---|
| spin  | 44.946 | 72.557 | 81.894 | 41.790 | 0.225 |
| still | 65.830 | 70.450 | 70.957 | 62.610 | 0.237 |
| move  | 53.968 | 68.752 | 70.889 | 52.605 | 0.232 |
| edit  | 25.269 | 50.313 | 61.431 | 22.778 | 0.165 |

The edit phase's per-frame update cost stays at 0.165 ms p50 / 0.202 ms
p95 / 0.317 ms p99 - gameplay edits do not synchronously mesh or upload
(the async mesher coalesces them), so the edit-time frame spikes on this
host come from rasterization, not from the edit path. Future perf tasks
should compare BOTH their scale table and this edit-phase update/wall
spread against this file.

## Reproduce

```
Xvfb :99 -screen 0 1280x720x24 &
DISPLAY=:99 VK_ICD_FILENAMES=<lavapipe icd> \
  WS_VOXEL_BENCH=23 WS_VOXEL_BENCH_MODE=scale WS_VOXEL_BENCH_VSYNC=0 \
  WS_VOXEL_BENCH_DISTANCE=64 ./build/linux/bin/voxel_game
# repeat with DISTANCE=128, 256; drop MODE=scale for the phase run
```
