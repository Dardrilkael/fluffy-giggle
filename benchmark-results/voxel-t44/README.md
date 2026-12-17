# Voxel T4.4 device-local storage and upload-budget comparison

Date: 2026-12-16
Base: `ca18f6089` plus the T4.4 working tree
Configuration: MSVC Release, fixed seed `0xC0FFEE` / `12648430`, fixed camera,
compatibility world, shadows off, immediate present (vsync off).

This is a same-host regression comparison against `../voxel-t43/`, not
target-hardware acceptance. All accepted captures came from the same final
Release executable. No build or performance-heavy test ran concurrently with a
capture.

## Host, protocol and reproduction

The host is unchanged from T4.1–T4.3: Windows 10 Home 19045, Intel Core
i3-9100F, AMD Radeon R7 200 Series with driver `27.20.1034.6`. Captures
requested 1920×1080 and used an actual 1920×1061 framebuffer. The declared
1080p/60 FPS, 2020-or-newer 6 GB GTX 1660 / RX 5600-class target remains
unmeasured.

```powershell
. .\tools\dev-shell.ps1
cmake --build --preset release --target voxel_game
apps/voxel_game/benchmarks/capture_scale.ps1 -Runs 3 -OutputDirectory "build/release/voxel-t44-standard-final"
apps/voxel_game/benchmarks/capture_scale.ps1 -Distances 512 -Runs 3 -Seconds 83 -OutputDirectory "build/release/voxel-t44-settled-512-final"
python apps/voxel_game/benchmarks/summarize_scale.py build/release/voxel-t44-standard-final benchmark-results/voxel-t44/summary.json
python apps/voxel_game/benchmarks/summarize_scale.py build/release/voxel-t44-settled-512-final benchmark-results/voxel-t44/settled-512-summary.json
```

The standard protocol is 23 seconds (three warm-up + 20 measured); extended 512
is 83 seconds (three warm-up + 80 measured). Each distance/protocol has three
accepted runs. The JSON summaries preserve every accepted run, per-run
percentiles and their medians. There were no rejected or repeated captures in
this final T4.4 sequence.

## Structural change being measured

Generic and packed meshes now share large device-local arena blocks, reusable
fenced staging and explicit vertex/index byte offsets. Suballocations and old
whole buffers retire separately after frames in flight; compaction relocates
into a fresh block. The application replaces its effective two-result upload
limiter with 1 MiB/update, 4 MiB bounded carry and eight results/update, with
one oversized first result allowed to make progress. Terminal results stay
cached in address-keyed mesher entries until admitted. Stale results consume an
integration slot but zero upload bytes.

The default block and staging sizes are 16 MiB and 1 MiB with four staging
slots. Tests use smaller arenas to force growth and compaction. The benchmark
uses production defaults; it is not a synthetic compaction microbenchmark and
has no per-compaction or per-copy-submission timing counter.

## Scene, draw budget and settled-state check

A settled scene has identical draws/triangles/mesh records/visible sections in
its final five one-second rows and zero mesh jobs and upload bytes there.

| Distance / capture | Settled final 5 s | Draws T4.3 -> T4.4 | Visible sections T4.3 -> T4.4 | Mesh records T4.3 -> T4.4 | Triangles T4.3 -> T4.4 |
|---|---|---:|---:|---:|---:|
| 128 / 23 s | yes | 217 -> 217 | 99 -> 99 | 600 -> 600 | 58,014 -> 58,014 |
| 256 / 23 s | yes | 744 -> 744 | 352 -> 352 | 2,280 -> 2,280 | 178,104 -> 178,060 median; individual runs vary slightly |
| 512 / 23 s | **no** | 2,740 -> 2,283 | 1,323 -> 1,113 | 4,614 -> 7,250 | 682,360 -> 565,464 |
| 512 / 83 s | yes | 2,740 -> 2,740 | 1,323 -> 1,323 | 8,792 -> 8,792 | 682,360 -> 682,486 median; individual runs vary slightly |

The settled long-distance scene retains 2.07 draws per visible section and the
three-draw section maximum. Standard 512 still integrates meshes in its final
five seconds and is not a controlled settled comparison. Its larger mesh-record
count beside fewer draws reflects different render-class integration progress,
not a relaxation of the per-section budget.

## Frame timings

Each cell is `T4.3 -> T4.4`, using medians of three per-run nearest-rank
percentiles, in milliseconds. GPU is the completed renderer command-buffer
timestamp, not a vertex/fragment-stage or individual render-pass measurement.

| Distance / capture | Update p50 | Update p95 | Update p99 | Wall p50 | Wall p95 | Wall p99 | GPU p50 | GPU p95 | GPU p99 |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 128 / 23 s | 0.777 -> 0.855 | 1.831 -> 2.715 | 2.564 -> 3.552 | 3.866 -> 4.260 | 4.510 -> 5.491 | 4.944 -> 7.963 | 3.646 -> 3.645 | 3.894 -> 3.892 | 3.916 -> 3.900 |
| 256 / 23 s | 2.497 -> 2.544 | 6.681 -> 5.347 | 6.979 -> 9.433 | 4.635 -> 5.178 | 8.232 -> 7.731 | 8.656 -> 11.021 | 4.417 -> 4.417 | 4.648 -> 4.647 | 4.664 -> 4.668 |
| 512 / 23 s, transient | 10.602 -> 13.634 | 13.224 -> 17.318 | 14.412 -> 19.944 | 12.178 -> 14.958 | 15.326 -> 19.070 | 16.757 -> 22.002 | 5.486 -> 5.160 | 6.777 -> 6.195 | 6.940 -> 6.226 |
| 512 / 83 s, settled | 10.578 -> 11.168 | 12.322 -> 17.522 | 14.022 -> 19.518 | 12.764 -> 13.172 | 14.476 -> 19.496 | 16.233 -> 21.573 | 6.921 -> 6.915 | 6.972 -> 6.990 | 7.041 -> 7.060 |

P95 changes relative to T4.3 are:

| Distance / capture | Update | Wall | GPU |
|---|---:|---:|---:|
| 128 / 23 s | **+48.28%** | **+21.75%** | -0.05% |
| 256 / 23 s | -19.97% | -6.09% | -0.02% |
| 512 / 23 s, transient | **+30.96%** | **+24.43%** | -8.59% |
| 512 / 83 s, settled | **+42.20%** | **+34.68%** | +0.26% |

Every p95 regression above 5% is retained and addressed:

- **Settled 128 update/wall:** T4.4 update p95 ranges from 1.850 to 3.162 ms
  and wall p95 from 5.452 to 6.406 ms, versus T4.3 ranges of 1.829–1.880 and
  4.383–4.523 ms. The median regression is therefore real, although the lowest
  new update run is near the old range. Final-five-second mean update instead
  falls 15.04%, draw submission falls 18.40%, there are no tail mesh jobs or
  uploads, and GPU p95 is unchanged. Existing counters do not identify the
  intermittent owner-thread spikes; this is not presented as a steady-state
  upload-cost measurement.
- **Settled 512 update/wall:** every T4.4 update p95 (17.471–19.349 ms) exceeds
  the T4.3 range (12.167–12.429 ms), and every wall p95 (19.371–21.852 ms)
  exceeds 14.278–14.657 ms. Final-five-second mean update rises only 5.54% and
  draw submission 4.35%, with zero tail mesh jobs/uploads, while the full
  measured-window p95 regressions are much larger. Streaming/update spikes are
  implicated by that distinction, but the counters do not separate per-mesh copy
  submission, fence acquisition, result-cache work or automatic compaction. No
  narrower cause is claimed. GPU p50/p95/p99 changes only -0.09%/+0.26%/+0.27%.
- **Standard 512 update/wall:** the p95 regressions exceed 5%, but this capture
  is not like-for-like settled work. T4.4 integrates 5,312 versus 3,276 mesh
  jobs (+62.15%) and uploads 50,074,704 versus 34,253,208 bytes (+46.19%), yet
  finishes with 210 fewer visible sections and 17.13% fewer triangles. These
  are transient scheduling/workload observations, not evidence of a settled GPU
  or CPU result. GPU p95 improves 8.59%.
- **256 is not a clean universal improvement:** update/wall p95 improves
  19.97%/6.09%, but update/wall p99 rises 35.16%/27.32%. Update p95 spans
  4.732–9.522 ms and wall p95 6.787–10.813 ms. Final-five-second update and
  draw submission improve 14.74%/12.38%, with no tail uploads and unchanged GPU
  p95. The wide run tails remain unresolved rather than being hidden by the
  median p95 improvement.

The settled-512 update/wall p95 values exceed 16.7 ms on this old reference
host. This does not constitute a target-GPU test, but it does mean T4.4 is not
claimed to satisfy the production frame-time gate.

## Uploads, startup and memory

Packed payload accounting remains `12 * vertices + 4 * indices`; the generic
same-topology equivalent is `32 * vertices + 4 * indices`. T4.4 changes where
those bytes live and when they are admitted, not their packed size.

| Distance / capture | Mesh jobs T4.3 -> T4.4 | Packed bytes T4.3 -> T4.4 | Generic bytes for T4.4 topology | Same-topology bytes saved |
|---|---:|---:|---:|---:|
| Startup, common region | n/a | 5,016,384 -> 5,016,384 | 10,590,144 | 5,573,760 (52.63%) |
| 128 / 23 s | 0 -> 0 | 0 -> 0 | 0 | n/a |
| 256 / 23 s | 806 -> 258 | 7,082,640 -> 2,362,464 | 4,985,552 | 2,623,088 (52.63%) |
| 512 / 23 s, transient | 3,276 -> 5,312 | 34,253,208 -> 50,074,704 | 105,615,968 | 55,541,264 (52.63%) |
| 512 / 83 s | 7,284 -> 6,782 | 69,177,672 -> 64,758,312 | 136,711,992 | 71,953,680 (52.63%) |

Actual measured-window deltas include different streaming work and are not a
new same-topology byte-format saving. The controlled packing benefit remains
52.63% from T4.2. Unit tests, not these one-second aggregate rows, prove exact
per-update byte/carry/result-cap behavior. Settled final-five-second rows prove
zero idle mesh jobs and upload bytes.

Median startup upload time rises from 56.53 to 80.49 ms at 128 (+42.38%), from
54.04 to 69.11 ms at 256 (+27.89%), from 55.60 to 71.43 ms in standard 512
(+28.47%), and from 53.96 to 72.24 ms in extended 512 (+33.88%). Startup payload
bytes are unchanged. Staged queue submission is new work, but the current timer
combines conversion/staging/create submission and cannot assign the increase to
one Vulkan operation. Settled measured-window mean upload time rises from
0.216 to 0.284 ms/frame (+31.36%); standard 512 rises from 0.348 to 0.896
ms/frame amid its different workload.

| Distance / capture | Peak private T4.3 | Peak private T4.4 | Change | Peak working-set change |
|---|---:|---:|---:|---:|
| 128 / 23 s | 229.438 MiB | 197.699 MiB | -13.83% | +0.47% |
| 256 / 23 s | 307.465 MiB | 403.402 MiB | +31.20% | -0.21% |
| 512 / 23 s, transient | 637.211 MiB | 660.070 MiB | +3.59% | -8.28% |
| 512 / 83 s | 711.180 MiB | 742.867 MiB | +4.46% | +0.36% |

These are external whole-process samples including CPU world, cached results,
mesh/staging and runtime allocations; they are not dedicated VRAM measurements.
Peak values are used because a final sample can coincide with teardown. The
mixed direction and magnitude across distances are retained without claiming a
single memory win.

## Capture anomalies and limits

- All twelve accepted captures have no error lines in stderr. Windows
  PowerShell 5.1 returned no redirected-process `ExitCode`; the wrapper required
  both complete output markers, as in earlier tasks. No accepted capture was
  discarded and no replacement sequence was needed.
- No images were inspected. Programmatic GPU readback, staged-offset,
  compaction/retirement, application-frame and deterministic replacement-failure
  assertions are separate correctness evidence.
- No moving/edit workload, production-streamer readback, per-pass GPU timing,
  per-copy/compaction CPU profile, native visual review, long soak or
  declared-target execution was performed. The upload policy was not tuned from
  a device-matrix sample.
- Process memory is not dedicated VRAM and p99 is not a maximum-hitch test. The
  60 FPS / p95 <=16.7 ms / p99 <=25 ms / no >50 ms hitch target remains open.
