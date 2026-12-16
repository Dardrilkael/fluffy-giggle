# Voxel T4.3 render-class batching comparison

Date: 2026-12-15
Base: `801b583f93c5223fbd3da75f9ac9cf9c1d4f1cc8` plus the T4.3 working tree
Configuration: MSVC Release, fixed seed `0xC0FFEE` / `12648430`, fixed camera,
compatibility world, shadows off, immediate present (vsync off).

This is a same-host regression comparison against `../voxel-t42/`, not
target-hardware acceptance. All accepted captures came from the same final
Release executable. No build or performance-heavy test ran concurrently with a
capture.

## Host, protocol and reproduction

The host is unchanged from T4.1/T4.2: Windows 10 Home 19045, Intel Core
i3-9100F, AMD Radeon R7 200 Series with driver `27.20.1034.6`. Captures
requested 1920×1080 and used an actual 1920×1061 framebuffer. The declared
1080p/60 FPS, 2020-or-newer 6 GB GTX 1660 / RX 5600-class target remains
unmeasured.

```powershell
. .\tools\dev-shell.ps1
cmake --build --preset release --target voxel_game
apps/voxel_game/benchmarks/capture_scale.ps1 -Runs 3 -OutputDirectory "build/release/voxel-t43-standard-final"
apps/voxel_game/benchmarks/capture_scale.ps1 -Distances 512 -Runs 3 -Seconds 83 -OutputDirectory "build/release/voxel-t43-settled-512-final-v2"
python apps/voxel_game/benchmarks/summarize_scale.py build/release/voxel-t43-standard-final benchmark-results/voxel-t43/summary.json
python apps/voxel_game/benchmarks/summarize_scale.py build/release/voxel-t43-settled-512-final-v2 benchmark-results/voxel-t43/settled-512-summary.json
```

The standard protocol is 23 seconds (three warm-up + 20 measured); extended 512
is 83 seconds (three warm-up + 80 measured). Each distance/protocol has three
accepted runs. The JSON summaries preserve every accepted run, per-run
percentiles and their medians. A separate eight-second launch smoke is not
included in these samples.

## Scene, draw budget and settled-state check

A settled scene has identical draws/triangles/mesh records/visible sections in
its final five one-second rows and zero mesh jobs and upload bytes there.

| Distance / capture | Settled final 5 s | Draws T4.2 -> T4.3 | Change | Visible sections | Mesh records T4.2 -> T4.3 | Triangles |
|---|---|---:|---:|---:|---:|---:|
| 128 / 23 s | yes | 649 -> 217 | -66.56% | 99 | 1,736 -> 600 | 58,014 |
| 256 / 23 s | yes | 2,218 -> 744 | -66.46% | 352 | 6,612 -> 2,280 | 178,104 median; one run 178,126 and one 178,060 |
| 512 / 23 s | **no** | 6,859 -> 2,740 | -60.05% | 1,152 -> 1,323 | 11,895 -> 4,614 | 585,504 -> 682,360 |
| 512 / 83 s | yes | 7,988 -> 2,740 | **-65.70%** | 1,323 | 25,823 -> 8,792 | 682,360 |

The settled-512 scene reaches 2.07 draws per visible section and the GPU
application-frame assertions independently require unique classes and at most
three terrain draws per visible section. Empty classes own no GPU handle. The
standard 512 rows still integrated mesh results in their final five seconds;
their draw reduction and timing are not a controlled settled comparison.

## Frame timings

Each cell is `T4.2 -> T4.3`, using medians of three per-run nearest-rank
percentiles, in milliseconds. GPU is the completed renderer command-buffer
timestamp, not a vertex/fragment-stage or individual render-pass measurement.

| Distance / capture | Update p50 | Update p95 | Update p99 | Wall p50 | Wall p95 | Wall p99 | GPU p50 | GPU p95 | GPU p99 |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 128 / 23 s | 0.669 -> 0.777 | 1.664 -> 1.831 | 2.234 -> 2.564 | 2.636 -> 3.866 | 3.882 -> 4.510 | 4.091 -> 4.944 | 2.498 -> 3.646 | 2.547 -> 3.894 | 2.575 -> 3.916 |
| 256 / 23 s | 2.769 -> 2.497 | 3.008 -> 6.681 | 3.527 -> 6.979 | 4.397 -> 4.635 | 4.753 -> 8.232 | 5.295 -> 8.656 | 3.337 -> 4.417 | 3.387 -> 4.648 | 3.422 -> 4.664 |
| 512 / 23 s, transient | 11.311 -> 10.602 | 14.399 -> 13.224 | 17.111 -> 14.412 | 14.547 -> 12.178 | 18.951 -> 15.326 | 22.354 -> 16.757 | 4.540 -> 5.486 | 5.936 -> 6.777 | 6.111 -> 6.940 |
| 512 / 83 s, settled | 12.065 -> 10.578 | 14.007 -> 12.322 | 15.680 -> 14.022 | 17.228 -> 12.764 | 19.138 -> 14.476 | 20.861 -> 16.233 | 6.855 -> 6.921 | 6.954 -> 6.972 | 7.027 -> 7.041 |

P95 changes relative to T4.2 are:

| Distance / capture | Update | Wall | GPU |
|---|---:|---:|---:|
| 128 / 23 s | **+10.04%** | **+16.18%** | **+52.89%** |
| 256 / 23 s | **+122.11%** | **+73.20%** | **+37.23%** |
| 512 / 23 s, transient | -8.16% | -19.13% | **+14.17%** |
| 512 / 83 s, settled | -12.03% | -24.36% | +0.26% |

Every p95 regression above 5% is retained and addressed:

- **Settled 128 and 256 GPU:** these are substantial reference-host
  regressions, not hidden by the lower draw count. T4.3 GPU p95 ranges are
  3.887–3.896 ms at 128 and 4.647–4.648 ms at 256; all runs exceed the T4.2
  ranges (2.540–2.640 and 3.378–3.392 ms). The atlas adds cell selection,
  continuous-UV LOD query and explicit-LOD sampling per fragment. The observed
  pattern is consistent with that new fragment work costing more at small/medium
  scale while batching offsets it at settled 512, where GPU p95 changes only
  0.26%. Whole-command-buffer timestamps cannot prove that attribution; no
  per-stage claim is made.
- **Settled 128 update/wall:** update p95 ranges from 1.829 to 1.880 ms and wall
  p95 from 4.383 to 4.523 ms. These coexist with the large GPU regression and
  lower geometry/draw counts. They remain measured small-scene regressions, not
  evidence of a batching win.
- **Settled 256 update/wall:** every T4.3 update p95 (5.150–6.713 ms) exceeds
  the tight T4.2 range (3.002–3.009 ms), and wall p95 rises from 4.749–4.755 to
  6.750–8.295 ms. Update p50 nevertheless improves and tail draw submission
  falls 20.56%; the final five seconds have no mesh jobs or uploads. Thus the
  regression is not explained by tail meshing, upload conversion or draw-loop
  iteration. Its remaining source is not isolated by the existing counters and
  is explicitly left as a reference-host performance regression for later
  profiling, rather than attributed speculatively to the mesher or shader.
- **Standard 512 GPU:** this exceeds 5%, but the two builds did not perform the
  same streaming work in 23 seconds. T4.3 integrated 20.18% more mesh jobs and
  reached 16.48% more final triangles and 171 more visible sections. Its GPU
  comparison is therefore a transient workload observation. The controlled
  settled-512 comparison is the relevant steady-state result: GPU p50/p95/p99
  changes only +0.96%/+0.26%/+0.20%, with tight T4.3 p95 range 6.970–6.976 ms.
  This does not erase the small-scene regressions above.

At settled 512, tail mean draw submission falls from 3.409 to 2.130 ms/frame
(-37.52%) and tail mean update from 12.312 to 10.719 ms/frame (-12.94%). This
is the intended CPU benefit, but update remains the largest measured cost and
2.130 ms of draw submission remains; the three-draw budget is not a claim that
all owner-thread overhead is gone.

## Uploads, startup and memory

Packed upload accounting is unchanged from T4.2: `12 * vertices + 4 * indices`.
The generic equivalent for the same topology is `32 * vertices + 4 * indices`.
Class batching changes ownership/draw fragmentation, not vertex or index bytes.

| Distance / capture | Mesh jobs T4.2 -> T4.3 | Packed bytes T4.2 -> T4.3 | Generic bytes for T4.3 topology | Same-topology bytes saved |
|---|---:|---:|---:|---:|
| Startup, common region | n/a | 5,016,384 -> 5,016,384 | 10,590,144 | 5,573,760 (52.63%) |
| 128 / 23 s | 0 -> 0 | 0 -> 0 | 0 | n/a |
| 256 / 23 s | 904 -> 806 | 8,030,592 -> 7,082,640 | 14,952,240 | 7,869,600 (52.63%) |
| 512 / 23 s, transient | 2,726 -> 3,276 | 28,335,240 -> 34,253,208 | 72,312,328 | 38,059,120 (52.63%) |
| 512 / 83 s | 7,350 -> 7,284 | 69,839,928 -> 69,177,672 | 146,041,752 | 76,864,080 (52.63%) |

Actual measured-window deltas include different streaming progress. The
controlled same-topology saving remains 52.63%; it is a T4.2 packing benefit,
not a new T4.3 reduction. Settled mean measured-window CPU upload time falls
from 0.510 to 0.216 ms/frame (-57.57%), and median startup upload time from
72.28 to 53.96 ms (-25.35%) with unchanged startup bytes. Settled worker mesh
time per frame falls from 3.670 to 2.856 ms, but streaming progress differs
slightly and this is not a per-job class-mask microbenchmark.

| Distance / capture | Peak private T4.2 | Peak private T4.3 | Change |
|---|---:|---:|---:|
| 128 / 23 s | 229.113 MiB | 229.438 MiB | +0.14% |
| 256 / 23 s | 310.062 MiB | 307.465 MiB | -0.84% |
| 512 / 23 s, transient | 544.113 MiB | 637.211 MiB | +17.11% |
| 512 / 83 s | 719.391 MiB | 711.180 MiB | -1.14% |

Settled peak working set falls from 515.879 to 498.754 MiB (-3.32%). Standard
512 memory reflects its greater streaming progress and is not a settled
comparison. These are external whole-process samples including CPU world,
mesh/staging and runtime allocations; they are not dedicated VRAM measurements.
Peak values are used because a final sample can coincide with teardown.

## Capture anomalies and limits

- The first extended sequence's run 0 stopped during renderer initialization,
  after `renderer2d_.init()` began and before any benchmark percentile or done
  marker. Its stdout contains only `bench:launch`; the capture wrapper failed
  correctly. That incomplete attempt is retained under
  `build/release/voxel-t43-settled-512-final/` and is not summarized as a
  performance sample. A fresh three-run sequence in `...-final-v2` completed;
  all three accepted runs settled and had both required markers.
- All nine standard and three replacement extended captures have no error lines
  in stderr. Windows PowerShell 5.1 returned no redirected-process `ExitCode`;
  the wrapper required the complete markers as in earlier tasks.
- No images were inspected. Programmatic GPU readback, application-frame
  horizon/turn checks and the per-section draw budget are separate correctness
  evidence. No moving/edit workload, per-pass GPU timing, production-streamer
  readback, native visual review, long soak or declared-target execution was
  performed.
- Process memory is not dedicated VRAM and p99 is not a maximum-hitch test. The
  60 FPS / p95 <=16.7 ms / p99 <=25 ms / no >50 ms hitch target remains open.
