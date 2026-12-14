# Voxel T4.1 — profile first

Date: 2026-12-13
Source captured: `8d5b1d774801c96df649d086fb6c463035b14e9c`
Status: complete; target-hardware acceptance remains open

## Scope

Recorded the current renderer before any T4.2 pipeline design or implementation.
No renderer, mesher, streaming, upload, gameplay or public ws API changed. Added
only repeatable benchmark capture/summary tooling, derived measurements and
documentation.

The concrete target class is **1080p/60 FPS on a 2020-or-newer 6 GB mid-range
GPU in the GTX 1660 / RX 5600 performance class**. The available AMD Radeon R7
200 / Intel i3-9100F machine is regression hardware only. No target acceptance,
dedicated-VRAM measurement or native visual claim is made.

## Tooling

- `apps/voxel_game/benchmarks/capture_scale.ps1` runs the existing Release scale
  benchmark sequentially with fixed dimensions, vsync/shadow settings and
  distances. It saves separate stdout/stderr logs, samples process working-set
  and private bytes every 250 ms, restores all environment overrides and checks
  for complete benchmark markers. `-RunOffset` repeats a selected failed run.
- `apps/voxel_game/benchmarks/summarize_scale.py` derives per-run and median
  JSON from those text files. It distinguishes settled tails from scenes still
  meshing/uploading and never inspects images.
- `apps/voxel_game/benchmarks/test_summarize_scale.py` covers launch/actual
  dimensions, aggregation, upload/vertex/index totals, settled detection and
  rejection of incomplete captures.
- `benchmark-results/voxel-t41/` contains the full protocol, tables, anomalies,
  every accepted run in `summary.json` and `settled-512-summary.json`.

## Capture commands and protocol

```powershell
. .\tools\dev-shell.ps1
cmake --build --preset release --target voxel_game
apps/voxel_game/benchmarks/capture_scale.ps1 -Runs 3 -OutputDirectory "build/release/voxel-t41-baseline"
apps/voxel_game/benchmarks/capture_scale.ps1 -Distances 512 -Runs 3 -Seconds 83 -OutputDirectory "build/release/voxel-t41-settled-512"
python apps/voxel_game/benchmarks/summarize_scale.py build/release/voxel-t41-baseline benchmark-results/voxel-t41/summary.json
python apps/voxel_game/benchmarks/summarize_scale.py build/release/voxel-t41-settled-512 benchmark-results/voxel-t41/settled-512-summary.json
```

The Release build passed. A stale Release source-glob check caused CMake to
reconfigure before linking; this was not a compile failure. The benchmark used
seed `12648430`, fixed camera, compatibility world, no scripted movement/edits,
shadows off and immediate present. Requested 1920×1080 produced an actual
1920×1061 framebuffer. Standard runs were 3+20 seconds; extended runs were
3+80 seconds. There are three accepted runs per distance.

## Results

Median frame/geometry results:

| Distance / capture | Settled final 5 s | Draws | Triangles | Update p50/p95/p99 ms | Wall p50/p95/p99 ms | GPU p50/p95/p99 ms | Peak private |
|---|---|---:|---:|---|---|---|---:|
| 128 / 23 s | yes | 649 | 58,014 | 0.683/1.291/2.264 | 3.132/4.040/4.967 | 2.490/2.502/2.516 | 235.285 MiB |
| 256 / 23 s | yes | 2,218 | 178,060 | 2.847/3.661/7.506 | 4.731/5.771/9.462 | 3.382/3.448/3.495 | 362.586 MiB |
| 512 / 23 s | **no** | 6,998 | 597,628 | 10.844/13.477/14.520 | 14.025/17.737/19.270 | 4.542/5.826/5.931 | 666.109 MiB |
| 512 / 83 s | yes | 7,988 | 682,388 | 11.756/13.583/15.366 | 16.885/18.721/20.570 | 6.506/6.587/6.655 | 870.117 MiB |

The standard 512 capture integrated two mesh results per frame throughout its
measurement window and grew from 2,218 to 6,998 draws. It is retained as a
streaming transient, not mislabeled as a steady baseline. Extended captures
reached zero mesh/upload work at measured second 59 and stayed settled for the
last 20 seconds.

Settled 512 had 25,815 resident mesh records and 1,323 visible vertical
sections. Final-five-second median mean update/draw submission/wall/GPU was
11.993/3.186/17.324/6.530 ms. Its measured window integrated 7,326 mesh jobs,
3,873,632 vertices, 5,810,448 indices and 147,198,016 upload bytes. Startup's
common initial region uploaded 10,590,144 bytes. Measured-window totals exclude
startup and warm-up; process memory is not dedicated VRAM.

The top three measured costs are:

1. Owner-thread update at long distance (11.993 ms settled mean, 13.583 ms
   whole-run p95).
2. Tile-mesh fragmentation and draw submission (7,988 draws, 25,815 records,
   3.186 ms settled mean submission).
3. Streaming mesh/upload volume (147,198,016 bytes, 7,326 jobs and 870.117 MiB
   peak private process memory in extended 512), with zero idle-tail uploads.

GPU numbers are whole completed-renderer-command-buffer intervals. No separate
opaque/cutout/liquid/HUD timing exists, so the report does not invent per-pass
attribution or assign the uninstrumented remainder of update to a subsystem.

## Capture anomalies

- An initial wrapper format expression failed before memory samples were
  written. The application independently completed, but that attempt is not in
  the accepted record. The wrapper was fixed and smoke-tested before the nine
  standard captures.
- This PowerShell 5.1 environment returned no process `ExitCode` for redirected
  game processes. The wrapper warns and validates both required benchmark
  markers; any available nonzero code remains fatal. Every accepted run has
  both markers and no Vulkan/error stderr line.
- The first extended run 2 terminated during `renderer2d_.init()` after the
  launch line, without a result or Vulkan error text. It was not counted. The
  exact command
  `apps/voxel_game/benchmarks/capture_scale.ps1 -Distances 512 -Runs 1 -RunOffset 2 -Seconds 83 -OutputDirectory "build/release/voxel-t41-settled-512"`
  completed and supplied accepted run 2. This is recorded as a capture failure,
  not silently called a renderer regression.
- Same-build standard-128 update p95 ranged 1.285–1.652 ms and standard-256
  ranged 2.958–3.914 ms. Later >5% regression analysis must account for this
  noise and use the matching standard/settled baseline.

## Focused verification

```powershell
python -B -m unittest discover -s "apps/voxel_game/benchmarks" -p "test_summarize_scale.py" -v
```

Result: **3/3 tests passed** in 0.098 seconds.

The final capture script was also parsed with
`System.Management.Automation.Language.Parser::ParseFile`: **zero syntax
errors**. Twelve accepted live application captures (nine standard and three
extended, including the retry) exercised process launch, logs, memory sampling,
completion checks and run-offset retry behavior. The separate failed attempts
remain documented above.

## Complete Debug gate

Run after the focused tests, with no concurrent build or capture:

```powershell
. .\tools\dev-shell.ps1
cmake --build --preset debug
ctest --preset debug --output-on-failure
```

The Debug build was already current (`ninja: no work to do`). CTest completed
with exit code 0: **2,594/2,594 tests passed, 0 failed, 0 skipped**, in
**1,152.97 seconds**. Test 1, `check_deps`, passed in 11.88 seconds. The
complete output also contains the test names, so this count is not inferred
from the process exit code alone.

## Documentation and open gates

Updated the production plan (T4.1 only), voxel roadmap, README, architecture
and app guidance. T4.2 has not started. No performance improvement is claimed.
The target-GPU 60 FPS/p95/p99/no-hitch gate, moving/edit benchmarks, dedicated
GPU memory, native rendered acceptance and later phase gates remain open.

No network endpoint, telemetry, public relay, store action, legal/trademark
clearance or public release was used or claimed. Unrelated
`apps/voxel_game/textures.rar`, `test_terrain_gen.cpp` and
`tools/__pycache__/` remain untouched and excluded from staging.
