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
  must be re-captured on such a machine before Phase 4 gates are judged.

Raw per-second CSV rows, the `bench:config` line and the final
percentile lines for every run are committed beside this file.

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
