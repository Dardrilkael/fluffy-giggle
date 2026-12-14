# Voxel T4.1 rendering profile

Date: 2026-12-13
Source: `8d5b1d774801c96df649d086fb6c463035b14e9c`
Configuration: MSVC Release, fixed seed `0xC0FFEE` / `12648430`, fixed camera,
compatibility world, shadows off, immediate present (vsync off).

This is a regression baseline, not target-hardware acceptance. No renderer,
mesher, streaming or upload implementation changed for the capture.

## Host and target

Capture host: Windows 10 Home 19045; Intel Core i3-9100F (4 cores / 4 logical
processors); 8,521,924,608 bytes of physical memory; AMD Radeon R7 200 Series,
2,147,483,648 bytes of WMI-reported adapter memory, driver `27.20.1034.6`.
MSVC 19.51.36248.0 built the executable. The captures requested a 1920×1080
window; the actual framebuffer was **1920×1061**.

The concrete acceptance class declared by T4.1 is **1080p, 60 FPS, on a 6 GB
mid-range GPU from 2020 or newer, in the GTX 1660 / RX 5600 performance class**.
The Radeon R7 200 and i3-9100F host does not meet that target. No target-GPU
frame-time, memory or hitch gate is closed by this record.

## Reproduction

Build once, then run without concurrent builds or other performance-heavy work:

```powershell
. .\tools\dev-shell.ps1
cmake --build --preset release --target voxel_game
apps/voxel_game/benchmarks/capture_scale.ps1 -Runs 3 -OutputDirectory "build/release/voxel-t41-baseline"
apps/voxel_game/benchmarks/capture_scale.ps1 -Distances 512 -Runs 3 -Seconds 83 -OutputDirectory "build/release/voxel-t41-settled-512"
python apps/voxel_game/benchmarks/summarize_scale.py build/release/voxel-t41-baseline benchmark-results/voxel-t41/summary.json
python apps/voxel_game/benchmarks/summarize_scale.py build/release/voxel-t41-settled-512 benchmark-results/voxel-t41/settled-512-summary.json
```

The standard captures last 23 seconds: three warm-up seconds followed by 20
measured seconds. The extended 512 captures last 83 seconds: three warm-up
seconds followed by 80 measured seconds. Every distance has three accepted
runs. `summary.json` retains every accepted run and the per-distance medians.

The capture wrapper saves stdout/stderr independently and samples process
working-set/private bytes every 250 ms. It does not build the application,
inspect images, change terrain environment inputs, or retain benchmark
environment overrides after exit. `-RunOffset` allows a specific failed run
number to be repeated without discarding successful captures.

## Scene and steady-state check

The scale mode has no scripted movement or edits. It begins with the same
256-chunk seed region at every distance, then streaming expands the resident
set. A scene is called settled here only when the final five one-second rows
have identical draws/triangles/mesh records/visible sections **and** zero mesh
jobs and upload bytes. This avoids treating a fixed camera as proof that
streaming had finished.

| Distance / capture | Settled final 5 s | Visible draws | Visible sections | Resident mesh records | Triangles | Emitted vertices / indices |
|---|---|---:|---:|---:|---:|---:|
| 128 / 23 s | yes | 649 | 99 | 1,736 | 58,014 | 116,028 / 174,042 |
| 256 / 23 s | yes | 2,218 | 352 | 6,612 | 178,060 | 356,120 / 534,180 |
| 512 / 23 s | **no** | 6,998 | 1,169 | 12,333 | 597,628 | 1,195,256 / 1,792,884 |
| 512 / 83 s | yes | 7,988 | 1,323 | 25,815 | 682,388 | 1,364,776 / 2,047,164 |

The visible vertex/index counts are derived exactly from the measured terrain
triangle counter and the current mesher's four-unique-vertices/six-indices quad
topology; they are not an independent resident-buffer counter. Visible sections
are the benchmark's `chunkvis` field, counted across the two vertical sections,
not a count of horizontal chunk columns. One 512 extended run differed by one
draw and 198 triangles from the median; the JSON preserves all three runs.

In the standard 512 capture, every one-second row still integrated two mesh
results per frame. Draws grew from 2,218 to the final 6,998 during the measured
window. The extended captures reached zero mesh/upload work at measured second
59 and remained settled for the final 20 seconds. Therefore the standard 512
row is a streaming-transient observation, not a steady long-distance baseline.

## Frame timings

Values below are medians of the three per-run nearest-rank percentiles, in
milliseconds. `update` is owner-thread update work. `wall` is the whole wall
frame. `gpu` is the Vulkan timestamp interval for the completed renderer
command buffer, **not** a separate opaque, cutout, liquid or HUD pass timing.
There is no per-pass attribution in this baseline.

| Distance / capture | Frames (median) | Update p50 / p95 / p99 | Wall p50 / p95 / p99 | GPU p50 / p95 / p99 |
|---|---:|---:|---:|---:|
| 128 / 23 s | 6,157 | 0.683 / 1.291 / 2.264 | 3.132 / 4.040 / 4.967 | 2.490 / 2.502 / 2.516 |
| 256 / 23 s | 4,065 | 2.847 / 3.661 / 7.506 | 4.731 / 5.771 / 9.462 | 3.382 / 3.448 / 3.495 |
| 512 / 23 s, not settled | 1,416 | 10.844 / 13.477 / 14.520 | 14.025 / 17.737 / 19.270 | 4.542 / 5.826 / 5.931 |
| 512 / 83 s, settled tail | 4,923 | 11.756 / 13.583 / 15.366 | 16.885 / 18.721 / 20.570 | 6.506 / 6.587 / 6.655 |

Extended-512 whole-run update p95 ranged from 13.391 to 13.826 ms and wall p95
from 18.456 to 19.020 ms. Standard-128 update p95 ranged from 1.285 to 1.652 ms
and standard-256 from 2.958 to 3.914 ms; these same-build spreads must be kept
when applying the later 5% regression rule.

For the settled final five seconds of the extended 512 captures, median
mean owner update was 11.993 ms, draw submission 3.186 ms, wall 17.324 ms and
GPU 6.530 ms. Upload and mesh-job counts were zero. The draw-submit figure is
CPU command recording/submission, not GPU execution. The remaining update time
is not assigned to an unmeasured subsystem by this record.

## Geometry generation, uploads and memory

Startup is the common initial 256-chunk region, before the measured window.
Its medians were 479.26 ms generation, 1,681.30 ms CPU meshing, 49.00 ms CPU
upload and **10,590,144 upload bytes** in the extended runs. Startup counts do
not expand with the requested render distance.

The following upload/geometry totals cover only each measured window; they
exclude startup and the three-second warm-up. CPU mesh values are worker time
observed when completed jobs integrate, not additional owner-thread time.

| Distance / capture | Mesh jobs | Uploaded vertices / indices | Upload bytes | Mean worker mesh ms/frame | Mean CPU upload ms/frame |
|---|---:|---:|---:|---:|---:|
| 128 / 23 s | 0 | 0 / 0 | 0 | 0.000 | 0.000 |
| 256 / 23 s | 944 | 469,296 / 703,944 | 17,833,248 | 0.572 | 0.036 |
| 512 / 23 s, not settled | 2,832 | 1,645,824 / 2,468,736 | 62,541,312 | 4.863 | 0.388 |
| 512 / 83 s, settled tail | 7,326 | 3,873,632 / 5,810,448 | 147,198,016 | 3.631 | 0.434 |

The 83-second upload total is 140.379 MiB: 32-byte generic `Vertex3D` data plus
32-bit indices, including replacements during streamed scene construction. It
is not resident VRAM and must not be added to process memory as though it were
a separate complete allocation.

| Distance / capture | Peak working set | Peak private bytes |
|---|---:|---:|
| 128 / 23 s | 100.180 MiB | 235.285 MiB |
| 256 / 23 s | 194.156 MiB | 362.586 MiB |
| 512 / 23 s, not settled | 462.227 MiB | 666.109 MiB |
| 512 / 83 s, settled tail | 601.688 MiB | 870.117 MiB |

These are external whole-process samples, including CPU world/mesh/staging and
runtime allocations; they are not a dedicated GPU-memory measurement. A final
sample can coincide with teardown, so peak values are reported rather than
presenting the last sample as steady resident memory.

## Top three measured costs

1. **Owner-thread work at long distance.** Settled 512 mean update was 11.993
   ms and whole-run p95 13.583 ms; wall p95 was 18.721 ms. CPU update, not the
   6.587 ms whole-frame GPU p95, is the largest measured frame-time constraint
   on this reference host. The profile does not pretend to subdivide the
   uninstrumented remainder of update.
2. **Tile-mesh fragmentation and draw submission.** The settled scene issued
   7,988 visible terrain draws and scanned 25,815 resident mesh records for
   1,323 visible sections. Settled draw submission alone averaged 3.186 ms.
   Draws rose 649 → 2,218 → 7,988 from 128 to settled 512. This is the measured
   batching/visibility cost, before choosing a T4.2/T4.3 implementation.
3. **Mesh/upload volume during scene construction.** Extended 512 integrated
   7,326 mesh results and 147,198,016 vertex/index bytes in its measured
   window, with 3.631 ms worker mesh time and 0.434 ms CPU upload time per
   frame averaged over that window. Peak private process memory reached
   870.117 MiB. Idle settled frames uploaded zero bytes; this is a streaming
   cost, not a fictitious per-frame steady upload.

These findings motivate the later packed-vertex, render-class batching and
byte-budgeted upload tasks, but this task makes no optimization or improvement
claim. GPU time is recorded as a separate whole-frame constraint, not falsely
listed as a per-pass cost.

## Capture anomalies and limits

- The first wrapper attempt hit a PowerShell format-expression error after its
  first sample. The application independently completed a valid 128 run, but
  that attempt had no memory samples and is excluded from the three-run record.
- Windows PowerShell 5.1 returned an unavailable process `ExitCode` for these
  redirected game processes. The wrapper reports that condition and requires
  both `bench:percentiles,scale,` and `bench: done`; any available nonzero exit
  code still fails the capture. All accepted runs have both markers and no
  Vulkan/error lines in stderr.
- The first extended run 2 terminated during `renderer2d_.init()` after only
  the launch line, with no benchmark result and no Vulkan error text. It was
  repeated with `-Runs 1 -RunOffset 2`; the retry completed normally. The failed
  attempt is not counted as a valid sample or represented as a code regression.
- No images were inspected. No native visual acceptance, dedicated VRAM
  measurement, moving/edit workload, per-pass GPU timing or declared-target
  execution was performed. The 60 FPS / p95 ≤16.7 ms / p99 ≤25 ms / no >50 ms
  hitch gate remains open on the declared target machine.
