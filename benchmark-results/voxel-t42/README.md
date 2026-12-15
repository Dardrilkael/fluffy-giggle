# Voxel T4.2 packed-vertex comparison

Date: 2026-12-15
Base: `b68515ce43ef0e4c0fad889390e0558efc254d0b` plus the T4.2 working tree
Configuration: MSVC Release, fixed seed `0xC0FFEE` / `12648430`, fixed camera,
compatibility world, shadows off, immediate present (vsync off).

This is a same-host regression comparison against `../voxel-t41/`, not
target-hardware acceptance. All accepted T4.2 captures came from one corrected
Release executable built after the rendering fix. No build or performance-heavy
test ran concurrently with a capture.

## Host, protocol and reproduction

The host is unchanged from T4.1: Windows 10 Home 19045, Intel Core i3-9100F,
AMD Radeon R7 200 Series with driver `27.20.1034.6`. Captures requested
1920×1080 and used an actual 1920×1061 framebuffer. The declared 1080p/60 FPS,
2020-or-newer 6 GB GTX 1660 / RX 5600-class target remains unmeasured.

```powershell
. .\tools\dev-shell.ps1
cmake --build --preset release --target voxel_game
apps/voxel_game/benchmarks/capture_scale.ps1 -Runs 3 -OutputDirectory "build/release/voxel-t42-standard-final-v2"
apps/voxel_game/benchmarks/capture_scale.ps1 -Distances 512 -Runs 3 -Seconds 83 -OutputDirectory "build/release/voxel-t42-settled-512-final-v2"
python apps/voxel_game/benchmarks/summarize_scale.py build/release/voxel-t42-standard-final-v2 benchmark-results/voxel-t42/summary.json
python apps/voxel_game/benchmarks/summarize_scale.py build/release/voxel-t42-settled-512-final-v2 benchmark-results/voxel-t42/settled-512-summary.json
```

The standard protocol is 23 seconds (three warm-up + 20 measured); extended 512
is 83 seconds (three warm-up + 80 measured). Each distance/protocol has three
accepted runs. `summary.json` and `settled-512-summary.json` preserve every
accepted run, per-run percentiles and their medians. A separate eight-second
launch smoke is not included in these samples.

## Scene and settled-state check

A settled scene has identical draws/triangles/mesh records/visible sections in
its final five one-second rows and zero mesh jobs and upload bytes there.

| Distance / capture | Settled final 5 s | Draws | Visible sections | Resident mesh records | Triangles |
|---|---|---:|---:|---:|---:|
| 128 / 23 s | yes | 649 | 99 | 1,736 | 58,014 |
| 256 / 23 s | yes | 2,218 | 352 | 6,612 | 178,060 |
| 512 / 23 s | **no** | 6,859 | 1,152 | 11,895 | 585,504 |
| 512 / 83 s | yes | 7,988 | 1,323 | 25,823 | 682,360 |

The standard 512 rows still integrated mesh results in the final five seconds;
they remain streaming-transient observations. The extended runs reached the
same 1,323 visible sections and 7,988 median draws as T4.1. Their final median
triangle count differed by only 28 (682,360 versus 682,388), while the JSON
retains small per-run differences. Draw counts did not decrease: render-class
batching is T4.3, outside this task.

## Frame timings

Each cell is `T4.1 -> T4.2`, using medians of three per-run nearest-rank
percentiles, in milliseconds. GPU is the completed renderer command-buffer
timestamp, not a vertex-stage or individual render-pass measurement.

| Distance / capture | Update p50 | Update p95 | Update p99 | Wall p50 | Wall p95 | Wall p99 | GPU p50 | GPU p95 | GPU p99 |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 128 / 23 s | 0.683 -> 0.669 | 1.291 -> 1.664 | 2.264 -> 2.234 | 3.132 -> 2.636 | 4.040 -> 3.882 | 4.967 -> 4.091 | 2.490 -> 2.498 | 2.502 -> 2.547 | 2.516 -> 2.575 |
| 256 / 23 s | 2.847 -> 2.769 | 3.661 -> 3.008 | 7.506 -> 3.527 | 4.731 -> 4.397 | 5.771 -> 4.753 | 9.462 -> 5.295 | 3.382 -> 3.337 | 3.448 -> 3.387 | 3.495 -> 3.422 |
| 512 / 23 s, transient | 10.844 -> 11.311 | 13.477 -> 14.399 | 14.520 -> 17.111 | 14.025 -> 14.547 | 17.737 -> 18.951 | 19.270 -> 22.354 | 4.542 -> 4.540 | 5.826 -> 5.936 | 5.931 -> 6.111 |
| 512 / 83 s, settled | 11.756 -> 12.065 | 13.583 -> 14.007 | 15.366 -> 15.680 | 16.885 -> 17.228 | 18.721 -> 19.138 | 20.570 -> 20.861 | 6.506 -> 6.855 | 6.587 -> 6.954 | 6.655 -> 7.027 |

P95 changes relative to the T4.1 medians are:

| Distance / capture | Update | Wall | GPU |
|---|---:|---:|---:|
| 128 / 23 s | +28.89% | -3.91% | +1.80% |
| 256 / 23 s | -17.84% | -17.64% | -1.77% |
| 512 / 23 s, transient | +6.84% | +6.84% | +1.89% |
| 512 / 83 s, settled | +3.12% | +2.23% | **+5.57%** |

The regression rule is addressed explicitly rather than inferred from average
FPS:

- Standard 128 update p95 has substantial same-build spread. T4.1 ranged from
  1.285 to 1.652 ms; T4.2 ranged from 1.397 to 2.220 ms. The T4.2 median is only
  0.012 ms above the T4.1 maximum, while update p50/p99 and all wall percentiles
  improved. This is retained as small-scene timing variance, not presented as a
  proven update-time optimization.
- Standard 512 update/wall p95 rose 6.84%, and update/wall p99 rose
  17.84%/16.00%. This exceeds 5%, but the two builds did not finish the same
  streaming workload in 23 seconds: measured mesh jobs changed from 2,832 to
  2,726 and final draws from 6,998 to 6,859. Neither capture has a settled tail,
  so the transient regression is reported without claiming a controlled
  steady-state cause or improvement.
- Settled extended 512 update and wall p95 rose 3.12% and 2.23%, below the 5%
  threshold. GPU p50/p95/p99 rose 5.36%/5.57%/5.59%. GPU p95 was tightly
  clustered in both builds (T4.1: 6.567–6.590 ms; T4.2: 6.948–6.995 ms), so
  this is a real reference-host regression, not explained away as noise. The
  packed vertex stage adds integer unpacking and normal reconstruction, which
  is consistent with the approximately 0.35 ms increase, but there is no
  per-stage timestamp to isolate causation. The layout task retains this cost
  in exchange for the measured byte/memory reduction; later GPU work must
  re-evaluate it on the declared target.

Settled-tail mean draw submission increased from 3.186 to 3.409 ms (+7.02%)
despite equivalent median draw counts. Mean measured-window CPU upload time
increased from 0.434 to 0.510 ms/frame (+17.51%), and median startup upload
time increased from 49.00 to 72.28 ms while startup bytes halved. These are the
costs of the current owner-thread conversion/recording path, not evidence that
packing eliminated CPU work. Draw submission remains a T4.3 target; no temporary
allocation elimination is claimed.

## Upload bytes and memory

Upload accounting is `12 * vertices + 4 * indices`, versus the old
`32 * vertices + 4 * indices`. For identical topology, every vertex saves 20
bytes and the vertex portion shrinks by 62.5%. Total vertex+index savings depend
on the index ratio.

| Distance / capture | Mesh jobs T4.1 -> T4.2 | Measured bytes T4.1 -> T4.2 | Actual byte change | Generic bytes for T4.2 topology | Same-topology bytes saved |
|---|---:|---:|---:|---:|---:|
| Startup, common region | n/a | 10,590,144 -> 5,016,384 | -52.63% | 10,590,144 | 5,573,760 |
| 128 / 23 s | 0 -> 0 | 0 -> 0 | n/a | 0 | 0 |
| 256 / 23 s | 944 -> 904 | 17,833,248 -> 8,030,592 | -54.97% | 16,953,472 | 8,922,880 |
| 512 / 23 s, transient | 2,832 -> 2,726 | 62,541,312 -> 28,335,240 | -54.69% | 59,818,840 | 31,483,600 |
| 512 / 83 s, settled tail | 7,326 -> 7,350 | 147,198,016 -> 69,839,928 | -52.55% | 147,439,848 | 77,599,920 |

The same-topology saving is exactly 52.63% in every nonempty row. Actual
measured-window deltas also include different streaming progress, especially in
the standard captures; they are not substituted for the controlled byte
formula. Extended measured vertices/indices were 3,879,996/5,819,994 in T4.2,
close to T4.1's 3,873,632/5,810,448. Extended upload volume fell from 140.379
to 66.605 MiB.

| Distance / capture | Peak private T4.1 | Peak private T4.2 | Change |
|---|---:|---:|---:|
| 128 / 23 s | 235.285 MiB | 229.113 MiB | -2.62% |
| 256 / 23 s | 362.586 MiB | 310.062 MiB | -14.49% |
| 512 / 23 s, transient | 666.109 MiB | 544.113 MiB | -18.31% |
| 512 / 83 s, settled tail | 870.117 MiB | 719.391 MiB | **-17.32%** |

Extended peak working set fell from 601.688 to 515.879 MiB. These are external
whole-process samples, including CPU world/mesh/staging and runtime allocations;
they are not dedicated VRAM measurements. The standard 512 memory comparison
also reflects its different transient progress. Peak values are used because a
final sample can coincide with teardown.

## Capture anomalies and limits

- All nine standard and three extended final captures completed on their first
  attempt in this final sequence. All have both required benchmark markers and
  no Vulkan/error lines in stderr. Windows PowerShell 5.1 again returned no
  redirected-process `ExitCode`; the wrapper therefore required the complete
  markers, as in T4.1.
- Extended T4.2 run 0 was slower (update p95 15.194 ms, wall p95 21.196 ms,
  wall p99 29.544 ms) but completed and settled normally. It remains in the
  three-run median and raw JSON rather than being discarded as inconvenient.
- Earlier startup heap corruption, conversion failures and recurring
  `VK_ERROR_DEVICE_LOST` attempts occurred during development, not in these
  accepted final captures. Their evidence and the lazy-packed-shadow workaround
  are recorded in the task report. Packed shadows remain unproven on this
  reference driver.
- No images were inspected. Programmatic packed/generic readback and the
  application-frame horizon/turn assertions are separate correctness evidence.
  No moving/edit workload, per-pass GPU timing, production-streamer readback,
  native visual review, long soak or declared-target execution was performed.
  Process memory is not dedicated VRAM, and p99 is not a maximum-hitch test.
  The 60 FPS / p95 <=16.7 ms / p99 <=25 ms / no >50 ms hitch target remains open.
