# Voxel T4.5 AO and smooth-light mesh-key comparison

Date: 2026-12-17
Base: `4692e69c3` plus the T4.5 working tree
Configuration: MSVC Release, fixed seed `0xC0FFEE` / `12648430`, fixed camera,
compatibility world, shadows off, immediate present (vsync off).

This is a same-host regression comparison against `../voxel-t44/`, with the
T4.1 meshing baseline retained where useful. It is not target-hardware
acceptance. All accepted captures came from the final shared-varying Release
executable after explicit shader regeneration. No build or performance-heavy
test ran concurrently with a capture.

## Host, protocol and reproduction

The host is unchanged from T4.1–T4.4: Windows 10 Home 19045, Intel Core
i3-9100F, AMD Radeon R7 200 Series with driver `27.20.1034.6`. Captures
requested 1920×1080 and used an actual 1920×1061 framebuffer. The declared
1080p/60 FPS, 2020-or-newer 6 GB GTX 1660 / RX 5600-class target remains
unmeasured.

```powershell
. .\tools\dev-shell.ps1
cmake --build --preset release --target ws_ui_regen_shaders
cmake --build --preset release --target voxel_game
apps/voxel_game/benchmarks/capture_scale.ps1 -Runs 3 -OutputDirectory "build/release/voxel-t45-standard-shared-varying"
apps/voxel_game/benchmarks/capture_scale.ps1 -Distances 512 -Runs 3 -Seconds 83 -OutputDirectory "build/release/voxel-t45-settled-512-final-v2"
python apps/voxel_game/benchmarks/summarize_scale.py build/release/voxel-t45-standard-shared-varying benchmark-results/voxel-t45/summary.json
python apps/voxel_game/benchmarks/summarize_scale.py build/release/voxel-t45-settled-512-final-v2 benchmark-results/voxel-t45/settled-512-summary.json
```

The standard protocol is 23 seconds (three warm-up + 20 measured); extended 512
is 83 seconds (three warm-up + 80 measured). Each distance/protocol has three
accepted runs: nine standard and three extended captures. The JSON summaries
preserve every accepted run, per-run percentiles and their medians. Every
accepted capture has complete percentile/done markers and no stderr error
lines.

## Structural change being measured

Each visible source face now receives four AO corner values and four reserved
light values. AO comes from the two tangent-adjacent side cells and diagonal
cell on the exterior plane. With both sides blocked the corner is AO0;
otherwise AO is `3 - side_u - side_v - diagonal`. `BlockDef::occludes` defines
opacity. The existing one-cell halo covers every probe.

Nonuniform AO/light source faces remain 1×1 quads. Uniform signatures merge
only when every AO/light corner, tile and render class matches. This preserves
bilinear equivalence instead of repeating a gradient across a larger quad.
Flat AO3/light0 planes retain their old geometry. The 12-byte packed layout is
unchanged; light stays zero and unshaded until Phase 5.

Packed terrain interpolates AO in `v_normal_ao.w`, the existing location-0
normal varying, and multiplies albedo lighting by `0.45 + 0.55 * AO/3`.
Generic meshes retain their old normal interface and `ao = 1` behavior. Edits
dirty unique resident sections in the 27-cell neighborhood so diagonal and
vertical AO dependencies rebuild.

## Scene, draw budget and settled-state check

A settled scene has identical draws/triangles/mesh records/visible sections in
its final five one-second rows and zero mesh jobs and upload bytes there.

| Distance / capture | Settled final 5 s | Draws T4.4 -> T4.5 | Visible sections | Mesh records | Triangles T4.4 -> T4.5 |
|---|---|---:|---:|---:|---:|
| 128 / 23 s | yes | 217 -> 217 | 99 -> 99 | 600 -> 600 | 58,014 -> 122,636 (+111.39%) |
| 256 / 23 s | yes | 744 -> 744 | 352 -> 352 | 2,280 -> 2,280 | 178,060 -> 371,772 (+108.79%) |
| 512 / 23 s | **no** | 2,283 -> 2,347 | 1,113 -> 1,141 | 7,250 -> 7,314 | 565,464 -> 1,198,992 (+112.04%) |
| 512 / 83 s | yes | 2,740 -> 2,740 | 1,323 -> 1,323 | 8,792 -> 8,792 | 682,486 -> 1,404,392 (+105.78%) |

The settled long-distance scene retains 2.07 draws per visible section and the
three-draw section maximum. The additional triangles are the cost of retaining
nonuniform AO/light signatures as separate quads. Standard 512 still integrates
meshes in its final five seconds and is not a controlled settled comparison.

## Frame timings

Each cell is `T4.4 -> T4.5`, using medians of three per-run nearest-rank
percentiles, in milliseconds. GPU is the completed renderer command-buffer
timestamp, not a vertex/fragment-stage or individual render-pass measurement.

| Distance / capture | Update p50 | Update p95 | Update p99 | Wall p50 | Wall p95 | Wall p99 | GPU p50 | GPU p95 | GPU p99 |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 128 / 23 s | 0.855 -> 0.571 | 2.715 -> 0.901 | 3.552 -> 1.840 | 4.260 -> 4.261 | 5.491 -> 4.380 | 7.963 -> 4.737 | 3.645 -> 4.066 | 3.892 -> 4.071 | 3.900 -> 4.075 |
| 256 / 23 s | 2.544 -> 2.594 | 5.347 -> 6.947 | 9.433 -> 8.694 | 5.178 -> 5.411 | 7.731 -> 8.538 | 11.021 -> 9.941 | 4.417 -> 5.205 | 4.647 -> 5.221 | 4.668 -> 5.238 |
| 512 / 23 s, transient | 13.634 -> 13.614 | 17.318 -> 17.067 | 19.944 -> 18.315 | 14.958 -> 14.905 | 19.070 -> 18.728 | 22.002 -> 19.930 | 5.160 -> 6.576 | 6.195 -> 8.292 | 6.226 -> 8.358 |
| 512 / 83 s, settled | 11.168 -> 10.680 | 17.522 -> 17.282 | 19.518 -> 18.894 | 13.172 -> 12.584 | 19.496 -> 19.089 | 21.573 -> 20.840 | 6.915 -> 9.476 | 6.990 -> 9.528 | 7.060 -> 9.589 |

P95 changes relative to T4.4 are:

| Distance / capture | Update | Wall | GPU |
|---|---:|---:|---:|
| 128 / 23 s | -66.81% | -20.23% | +4.60% |
| 256 / 23 s | **+29.92%** | **+10.44%** | **+12.35%** |
| 512 / 23 s, transient | -1.45% | -1.79% | **+33.85%** |
| 512 / 83 s, settled | -1.37% | -2.09% | **+36.31%** |

Every available p95 regression above 5% is explicitly retained:

- **Settled 256 update/wall/GPU:** the three new update p95 values span
  6.900–6.959 ms, wall 8.473–8.561 ms and GPU 5.220–5.222 ms. Old ranges were
  4.732–9.522, 6.787–10.813 and 4.611–4.651 ms. Thus the GPU regression is
  consistently outside the old range, while the CPU comparison lies inside
  wide pre-existing run variation. Final-five-second mean update rises
  2.76797 -> 3.15524 ms and draw submission 0.62119 -> 0.69477 ms with zero
  tail jobs/uploads; 108.79% more visible triangles and AO fragment work are
  consistent with the GPU increase, but whole-command-buffer timestamps cannot
  assign it to a pipeline stage.
- **Transient standard-512 GPU:** new GPU p95 spans 8.285–8.294 ms versus
  6.192–6.197 ms. The final scene has 64 more draws and 633,528 more triangles,
  with 102,649,104 versus 50,074,704 measured upload bytes and 5,360 versus
  5,312 mesh jobs. Streaming work differs, so this is not a settled like-for-
  like GPU or CPU result. Update/wall p95 improve slightly.
- **Settled 512 GPU:** every new p95 (9.527–9.529 ms) exceeds the old range
  (6.988–7.008 ms), with draws/sections/records unchanged and triangles up
  105.78%. Final-five-second mean GPU rises 6.93837 -> 9.49120 ms. AO shading
  and the extra rasterized geometry are the measured workload changes; no
  narrower vertex/fragment attribution is claimed. Update/wall p95 improve
  slightly, but update p95 remains 17.282 ms on this old reference host.
- **128 does not cross the p95 rule:** GPU p95 rises 4.60%, below 5%, although
  GPU p50 rises 11.55%. Update/wall p95 improve. The new GPU p95 range is
  4.069–4.072 ms versus 3.650–3.895 ms; this small-scene cost remains visible
  rather than being discarded.

The corresponding GPU p99 regressions at 256, transient 512 and settled 512 are
+12.21%, +34.24% and +35.82%. Update/wall p99 improve at every distance in this
sequence, but p99 is not a maximum-hitch bound. Settled-512 wall p95 remains
19.089 ms on this reference host; the production 16.7 ms p95 frame-time gate
remains open for declared-target hardware, and no acceptance is claimed.

## Mesh size, startup meshing and uploads

Startup is the common initial 256-chunk region. T4.1 used generic 32-byte
vertices; T4.4 and T4.5 use 12-byte packed vertices. Packed accounting is
`12 * vertices + 4 * indices`, or 72 bytes per four-vertex/six-index quad.
The generic equivalent for the same topology is 152 bytes per quad.

| Build | Startup CPU mesh | Startup upload | Packed bytes | Generic bytes for that topology |
|---|---:|---:|---:|---:|
| T4.1 extended | 1,681.30 ms | 49.00 ms | n/a | 10,590,144 actual generic |
| T4.4 extended | 1,764.61 ms | 72.24 ms | 5,016,384 | 10,590,144 equivalent |
| T4.5 extended | 2,190.97 ms | 116.86 ms | 10,638,072 | 22,458,152 equivalent |

Against T4.4, T4.5 startup meshing rises 24.16%, packed bytes 112.07% and
upload time 61.77%. Against T4.1, startup meshing rises 30.31%; actual upload
bytes rise only 0.45% because the roughly doubled quad count offsets most of
the 52.63% same-topology packed-format saving. The T4.5 packed representation
still saves 52.63% against generic storage of **its own** topology. The startup
timer combines conversion/staging/create submission and cannot assign its
increase to one operation.

Measured-window upload/job totals are:

| Distance / capture | Mesh jobs T4.4 -> T4.5 | Packed bytes T4.4 -> T4.5 | Generic bytes for T4.5 topology |
|---|---:|---:|---:|
| 128 / 23 s | 0 -> 0 | 0 -> 0 | 0 |
| 256 / 23 s | 258 -> 230 | 2,362,464 -> 4,423,608 (+87.25%) | 9,338,728 |
| 512 / 23 s, transient | 5,312 -> 5,360 | 50,074,704 -> 102,649,104 (+104.99%) | 216,703,664 |
| 512 / 83 s | 6,782 -> 6,766 | 64,758,312 -> 131,038,272 (+102.35%) | 276,636,352 |

These totals include streamed replacements and differing transient work; they
are not resident VRAM. Settled final-five-second rows prove zero idle mesh jobs
and upload bytes. Unit tests prove the unchanged per-update byte/result/carry
rules.

Startup mesh/upload changes at the other distances are consistent with the
common-region cost: startup meshing is 2,192.72 / 2,190.64 / 2,197.04 ms at
128 / 256 / standard 512 (+20.23% / +24.69% / +25.30% against T4.4), and
startup upload is 117.42 / 118.15 / 118.11 ms (+45.88% / +70.96% / +65.35%).

## Process memory

| Distance / capture | Peak private T4.4 | Peak private T4.5 | Change | Peak working-set change |
|---|---:|---:|---:|---:|
| 128 / 23 s | 197.699 MiB | 206.281 MiB | +4.34% | +8.64% |
| 256 / 23 s | 403.402 MiB | 463.453 MiB | +14.89% | +32.05% |
| 512 / 23 s, transient | 660.070 MiB | 901.461 MiB | +36.57% | +52.02% |
| 512 / 83 s | 742.867 MiB | 1,288.988 MiB | +73.52% | +52.75% |

These are external whole-process samples including CPU world, cached results,
mesh/staging and runtime allocations; they are not dedicated VRAM measurements.
Peak values are used because a final sample can coincide with teardown. The
large long-distance increase is retained as a cost of AO-aware mesh geometry
and its associated storage, not hidden by the unchanged draw count.

## Rejected captures and shader-interface investigation

Four extended attempts with a separate location-4 AO varying were rejected;
none contributes to the accepted summaries:

| Directory | Last actual row | Failure evidence |
|---|---:|---|
| `build/release/voxel-t45-settled-512-final/` | 28 s | `buffer arena queue submit failed`, then `vkAcquireNextImageKHR failed (VkResult -4)` |
| `build/release/voxel-t45-settled-512-rerun/` | 26 s | failed arena submissions, then `vkQueueSubmit failed (VkResult -4)` |
| `build/release/voxel-t45-no-ao-diagnostic/` | incomplete | fragment AO forced to 1 but separate varying retained; failed arena submissions, then `vkQueueSubmit failed (VkResult -4)` |
| `build/release/voxel-t45-settled-512-restored/` | 24 s | failed arena submissions, then `vkQueueSubmit failed (VkResult -4)` |

`VkResult -4` is `VK_ERROR_DEVICE_LOST`. The failing arena submission is the
observed failure site, not proof of an arena lifetime defect. Inspection of
arena fencing/submission, suballocation, mesh retirement/compaction and mesh
recording established no root cause. Windows event inspection found no
corresponding display-driver/TDR event in the first failure window and only an
unrelated DistributedCOM warning in the second. No driver TDR, out-of-memory,
shader-compiler defect or arena bug is asserted as proven.

Controlled completion checks then isolated the interface:

1. A clean Release source export of committed T4.4 (`4692e69c3`) completed the
   current-host 83-second protocol in
   `build/release/voxel-t44-current-host-diagnostic/`: 2,740 draws, 682,360
   triangles, 8,792 mesh records, 1,323 visible sections and no errors. This
   rules out a simple inability of the current host to finish that workload.
2. A temporary T4.5 build retaining AO-aware CPU geometry/uploads but removing
   the AO vertex/fragment interface completed in
   `build/release/voxel-t45-t44-interface-diagnostic/`: 2,740 draws, 1,404,546
   triangles, 8,792 records, 1,323 sections and no errors. This isolates the
   failure from the increased mesh/upload volume. It is diagnostic-only, not
   final AO-shaded performance evidence.
3. AO moved into the existing normal varying's `w`, eliminating the separate
   varying location while retaining interpolated AO. A smoke capture completed,
   followed by all nine final standard and all three final extended captures.
   The earlier `build/release/voxel-t45-standard-final/` measurements predate
   this final interface and are superseded, not accepted evidence.

This supports an interface-specific workaround on the reference driver; it does
not establish the driver's internal mechanism. The shader comment records the
compatibility constraint so the location-4 form is not reintroduced casually.
Native visual review and validation-layer clearance remain unavailable.

## Other limits

- No images were inspected. Programmatic CPU goldens and real-GPU numeric
  readback are separate correctness evidence from these timing captures.
- No moving/edit workload, production-streamer readback, per-pass GPU timing,
  native visual review, long soak or declared-target execution was performed.
- Process memory is not dedicated VRAM and p99 is not a maximum-hitch test. The
  60 FPS / p95 <=16.7 ms / p99 <=25 ms / no >50 ms hitch target remains open.
- Phase 5 must supply actual propagated light. T4.5 reserves and merge-keys the
  field but intentionally leaves it zero and unshaded.
