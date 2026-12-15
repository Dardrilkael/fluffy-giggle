# Voxel T4.2 — packed voxel vertex and pipeline

Date: 2026-12-15
Base: `b68515ce43ef0e4c0fad889390e0558efc254d0b`
Status: implementation, rendering correction and Release performance record complete; external acceptance gates remain open

## Scope

Extended `ws::ui::r3d` rather than adding app-side Vulkan or a new render
library. Terrain now uses a 12-byte `VoxelVertex`, 32-bit indices, typed
`VoxelMesh` handles and create/destroy/draw APIs. The generic 32-byte
`Vertex3D` API and its crack/target-overlay users remain unchanged. Registry
entries and recorded commands carry explicit generic/voxel identity, including
wrong-family/stale-handle rejection and generation-counted slot reuse.

Packed main, no-depth-write and shadow paths share the generic material,
lighting, bounds and `(layer,camera_epoch)` replay behavior. The fragment stage
remains the common `mesh.frag`. Buffers remain host-visible with one allocation
per section/tile mesh. This task does not implement T4.3 render-class batching,
T4.4 device-local/staged/suballocated buffers, AO shading or propagated light.

## Packed layout and coordinate contract

`VoxelVertex` is exactly 12 bytes:

| Offset | Field | Representation |
|---:|---|---|
| 0 | position XYZ | three `u16` section-local integers |
| 6 | UV repeats | two `u8` integers |
| 8 | tile | `u8` |
| 9 | face | `VoxelFace`, values 0–5 |
| 10 | AO | `u8`, values 0–3; currently initialized to 3 |
| 11 | light | reserved `u8`; currently zero |

Location 0 is `R16G16B16A16_UINT`, carrying position XYZ and both UV bytes in
W. Location 1 is `R8G8B8A8_UINT`, carrying tile/face/AO/light. Stride is 12
bytes. `MeshPush` remains 128 bytes and `ShadowPush` 96 bytes.

The mesher retains renderer-independent float vertices and the proper rotation
`(x,-y,-z)`. The shared `section_render_min({cx,cy,cz})` returns the minimum
render-space corner:

```text
(16*cx, -64*cy-64, -16*cz-16)
```

For every axis, packing computes `local = input-minimum`; drawing translates by
the same minimum, and both shaders reconstruct `minimum + local` (plus the
ordinary transform rotation/scale). This translation-only local conversion
preserves source winding and normals and agrees with bounding-sphere/culling
placement. Actual-mesher tests restore positions using the shader's exact
arithmetic and pin every grass/wood face, atlas tile, UV, index and winding.

`pack_voxel_mesh` returns a temporary `VoxelMeshData`; retained upload staging
copies its vertices and moves its indices. This is not a zero-temporary-
allocation conversion. All replacement meshes must pack/create before the old
complete section is destroyed.

## Rendering investigation and root cause

The investigation distinguished face generation, atlas selection and supplied
values rather than treating successful startup or a small cube as sufficient.
Exact real-mesher goldens and six-direction neighbor-suppression tests found no
face/atlas mismatch. GPU cube comparisons at UV repeats 1, 2, 16, 64 and 255
were all byte-identical, ruling out greedy UV repetition for the tested
bindless-tier scene.

The actual defect was the application-supplied packed coordinate convention.
An intermediate high-edge representation subtracted Y/Z from a section origin,
while the shaders added those local coordinates. It could not reconstruct the
source positions. The old CPU restoration test accidentally implemented a
transform different from the GPU and therefore gave false confidence. The fix
is the shared minimum-corner rule above in `chunk_layout.hpp`,
`voxel_packing.hpp` and `renderer.cpp`; no shader-axis reflection was added.

A new real-world A/B initially reported 124,506 differing bytes before that
fix. After the production correction, an intermediate comparison still showed
151,533 differing bytes because the diagnostic harness incorrectly applied the
packed section translation to generic world-space meshes as well. The harness
now uses identity transforms for generic world-space positions and section
origins only for packed local positions. With the application's actual
culling, opaque pass and far-to-near-alpha order, the final comparison reported
**0 differing bytes and 0 maximum channel delta**.

The application-frame regression changed from:

```text
sky ratio: 0.599414
horizon row: 137 of 240 (expected < 120)
bottom-center pixel: 39,39,41
turn displacement: 0 px (expected <= -20)
```

to:

```text
sky ratio: 0.400104
horizon row (north): 93 of 240
bottom-center pixel: 45,82,141
look after ten-degree turn: 0.173616,0,-0.984813
horizon row (east): 86 of 240
terrain displacement (east - north): -36 px
```

These are text/numeric readback results; no images were inspected.

## Driver and diagnostic anomalies

- The original packed pipeline used a three-component 16-bit position
  attribute and deterministically terminated with native exit `-1073741676` /
  `0xC0000374` on the reference AMD driver. Instrumentation isolated packed
  shadow-pipeline creation. Combining position and UV into
  `R16G16B16A16_UINT` retained the 12-byte public layout and avoided that
  three-component pipeline-creation crash.
- Recurring initialization / `VK_ERROR_DEVICE_LOST` attempts were preserved as
  anomalies, not accepted captures. Packed shadow creation is now deferred
  until a real packed caster is submitted; one failed attempt disables only
  packed shadows for that resource lifetime. This avoids the old-AMD compiler
  fault during shadows-off startup but does **not** prove packed shadows work.
- Thousands of initial `#4200 voxel mesh contains an unrepresentable vertex`
  errors exposed the first invalid app-side conversion. The final
  minimum-corner conversion passes the real-mesher and GPU world regressions.
- An earlier corrupt Debug `renderer3d.cpp.obj` / `ws_ui.lib` caused `LNK1236`.
  Only those corrupt outputs were removed and regenerated. The then-complete
  2,599/2,599 gate predates later fixes and is not cited as final verification.
- The GPU executable originally returned CTest success after a device-based
  early return with zero assertions. Windows now creates a hidden one-pixel
  native surface. `vkCreateWin32SurfaceKHR` is retrieved through
  `vkGetInstanceProcAddr`, as `volk.lib` does not export that global symbol in
  this build. Direct execution now demonstrates real assertions.
- The Khronos validation layer is unavailable on the reference host. Its zero
  message count is not validation evidence. The real-world harness uses legacy
  `World::generate`, not the production sampler/streamer.

## Focused verification

```powershell
. .\tools\dev-shell.ps1
cmake --build --preset debug --target test_voxel_logic test_voxel_frame_gpu
ctest --preset debug -R "voxel_logic|voxel_frame_gpu" --output-on-failure
build/debug/bin/test_voxel_frame_gpu.exe --success
```

Results on the AMD reference device:

- Focused CTest selection: **81/81 passed**, 0 failed, in 112.16 seconds.
- Direct GPU executable: **3/3 cases and 76/76 assertions passed**, 0 skipped.
- Repeated-UV cubes: zero differing bytes for every tested repeat.
- Actual-world packed/generic comparison: zero differing bytes and zero maximum
  channel delta, with 10/10 assertions in that case.
- Application frame: 16/16 assertions, including the horizon and turn values
  above.
- Exact packed section-origin, restoration, rejection, face/tile/UV/winding and
  neighbor-suppression CPU cases passed.

The 320×240 legacy-world readback does not certify packed shadows, the chunked
texture tier, production streaming, another GPU or native gameplay acceptance.

## Shader verification

```powershell
& .\tools\compile_shaders.ps1 -Check -Compiler "E:\ClaudeTemp\glslang-16.6.0\bin\glslang.exe"
```

The pinned glslang 16.6.0 check passed: both `spirv.h` and `mesh_spirv.h` are
in sync with all current shader sources. Both `voxel.vert` and
`voxel_shadow.vert` use the same placement rule. Committed SPIR-V supplies
`kVoxelVertSpv` and `kVoxelShadowVertSpv`; normal builds invoke no shader
compiler. Direct word decoding during implementation verified the generated
integer attributes and locations, including the four-component RGBA16 input;
the final freshness check confirms those inspected words still match source.

## Complete Debug gate

```powershell
. .\tools\dev-shell.ps1
cmake --build --preset debug
ctest --preset debug --output-on-failure
```

The final gate exited 0: **2,603/2,603 tests passed, 0 failed, 0 skipped**, in
**1,239.41 seconds**. Test 1, `check_deps`, passed in 15.04 seconds. The
complete output contains the test names and totals. The deliberately stopped
gate and older pre-fix gates are not delivery evidence.

## Corrected Release build and smoke

The corrected Release `voxel_game` target built successfully after the shader
check. A separate eight-second 128-distance smoke completed with both required
benchmark markers, a settled final five seconds, 649 draws and 58,014
triangles. Its update/GPU p95 was 1.831/2.373 ms and peak private process memory
was 228.9 MiB. This is a launch/protocol smoke, not one of the three-run
performance samples. As in T4.1, PowerShell 5.1 returned no redirected-process
`ExitCode`; the wrapper therefore required the complete output markers.

## Release performance comparison

All accepted captures came from the corrected Release build above, with no
concurrent build or performance-heavy work. Nine standard and three extended
captures completed; every distance/protocol has three accepted runs. The final
sequence required no retries. Every accepted log has both required benchmark
markers and no Vulkan/error lines in stderr. PowerShell 5.1 again returned no
redirected-process `ExitCode`, so the wrapper's complete-marker validation was
required.

```powershell
apps/voxel_game/benchmarks/capture_scale.ps1 -Runs 3 -OutputDirectory "build/release/voxel-t42-standard-final-v2"
apps/voxel_game/benchmarks/capture_scale.ps1 -Distances 512 -Runs 3 -Seconds 83 -OutputDirectory "build/release/voxel-t42-settled-512-final-v2"
python apps/voxel_game/benchmarks/summarize_scale.py build/release/voxel-t42-standard-final-v2 benchmark-results/voxel-t42/summary.json
python apps/voxel_game/benchmarks/summarize_scale.py build/release/voxel-t42-settled-512-final-v2 benchmark-results/voxel-t42/settled-512-summary.json
```

Each cell below is `T4.1 -> T4.2`, using medians of three per-run nearest-rank
percentiles, in milliseconds. The T4.1 baseline source is `8d5b1d774`; both
protocols use seed 12,648,430, a fixed camera, shadows off and an actual
1920×1061 framebuffer on the same Radeon R7 200/i3-9100F host.

| Distance / capture | Settled | Draws | Update p50 / p95 / p99 | Wall p50 / p95 / p99 | GPU p50 / p95 / p99 |
|---|---|---:|---|---|---|
| 128 / 23 s | yes -> yes | 649 -> 649 | 0.683 / 1.291 / 2.264 -> 0.669 / 1.664 / 2.234 | 3.132 / 4.040 / 4.967 -> 2.636 / 3.882 / 4.091 | 2.490 / 2.502 / 2.516 -> 2.498 / 2.547 / 2.575 |
| 256 / 23 s | yes -> yes | 2,218 -> 2,218 | 2.847 / 3.661 / 7.506 -> 2.769 / 3.008 / 3.527 | 4.731 / 5.771 / 9.462 -> 4.397 / 4.753 / 5.295 | 3.382 / 3.448 / 3.495 -> 3.337 / 3.387 / 3.422 |
| 512 / 23 s | no -> no | 6,998 -> 6,859 | 10.844 / 13.477 / 14.520 -> 11.311 / 14.399 / 17.111 | 14.025 / 17.737 / 19.270 -> 14.547 / 18.951 / 22.354 | 4.542 / 5.826 / 5.931 -> 4.540 / 5.936 / 6.111 |
| 512 / 83 s | yes -> yes | 7,988 -> 7,988 | 11.756 / 13.583 / 15.366 -> 12.065 / 14.007 / 15.680 | 16.885 / 18.721 / 20.570 -> 17.228 / 19.138 / 20.861 | 6.506 / 6.587 / 6.655 -> 6.855 / 6.954 / 7.027 |

The standard 512 T4.2 captures still integrated 554 mesh jobs in their final
five seconds and are streaming transients. Extended captures all settled, with
zero tail jobs/uploads and the same 1,323 visible sections and 7,988 median
draws as T4.1. Render-class batching was not part of this task.

Upload accounting uses the actual captured vertex/index counts, not expected
values. Generic-equivalent bytes are `32 * vertices + 4 * indices`; packed bytes
are `12 * vertices + 4 * indices`.

| Distance / capture | Mesh jobs T4.1 -> T4.2 | Measured bytes T4.1 -> T4.2 | Generic bytes for T4.2 topology | Same-topology bytes saved |
|---|---:|---:|---:|---:|
| Startup | n/a | 10,590,144 -> 5,016,384 | 10,590,144 | 5,573,760 (52.63%) |
| 256 / 23 s | 944 -> 904 | 17,833,248 -> 8,030,592 | 16,953,472 | 8,922,880 (52.63%) |
| 512 / 23 s, transient | 2,832 -> 2,726 | 62,541,312 -> 28,335,240 | 59,818,840 | 31,483,600 (52.63%) |
| 512 / 83 s, settled tail | 7,326 -> 7,350 | 147,198,016 -> 69,839,928 | 147,439,848 | 77,599,920 (52.63%) |

Standard 128 had zero measured-window uploads in both builds. Actual measured
window byte deltas include streaming-progress differences; the same-topology
column is the controlled comparison. Extended measured vertices/indices were
3,879,996/5,819,994 versus T4.1's 3,873,632/5,810,448. Extended upload volume
fell from 140.379 to 66.605 MiB.

| Distance / capture | Peak private T4.1 | Peak private T4.2 | Change |
|---|---:|---:|---:|
| 128 / 23 s | 235.285 MiB | 229.113 MiB | -2.62% |
| 256 / 23 s | 362.586 MiB | 310.062 MiB | -14.49% |
| 512 / 23 s, transient | 666.109 MiB | 544.113 MiB | -18.31% |
| 512 / 83 s, settled tail | 870.117 MiB | 719.391 MiB | **-17.32%** |

Extended peak working set fell from 601.688 to 515.879 MiB. Process private and
working-set samples include CPU/world/staging/runtime allocations; neither is a
dedicated-VRAM measurement.

### Regression review

- Standard 128 update p95 rose 28.89% relative to its baseline median, but T4.1
  itself ranged from 1.285 to 1.652 ms and T4.2 from 1.397 to 2.220 ms. The new
  median is only 0.012 ms above the old same-build maximum, while update
  p50/p99 and all wall percentiles improved. It is reported as small-scene
  timing variance, not an optimization claim.
- Standard 512 update/wall p95 both rose 6.84%; update/wall p99 rose
  17.84%/16.00%. This exceeds 5%, but mesh jobs changed from 2,832 to 2,726 and
  final draws from 6,998 to 6,859, with neither tail settled. These are retained
  as transient regressions, not compared as though streaming work were equal.
- Settled extended update/wall p95 rose 3.12%/2.23%. GPU p50/p95/p99 rose
  5.36%/5.57%/5.59%. GPU p95 was tightly clustered in both builds (T4.1:
  6.567–6.590 ms; T4.2: 6.948–6.995 ms), so this is a real reference-host
  regression. Integer unpacking and normal reconstruction are consistent with
  the approximately 0.35 ms increase, but no per-stage timestamp isolates the
  cause. It remains documented alongside the byte/memory benefit for later GPU
  work; no target-GPU inference is made.
- Extended mean measured-window CPU upload time increased from 0.434 to 0.510
  ms/frame (+17.51%), median startup upload time from 49.00 to 72.28 ms, and
  settled-tail mean draw submission from 3.186 to 3.409 ms (+7.02%). Packing
  halves bytes but does not eliminate conversion or recording cost. Temporary
  conversion allocations remain as described above; draw submission remains a
  T4.3 concern.

Extended T4.2 run 0 was slower (update p95 15.194 ms, wall p95 21.196 ms, wall
p99 29.544 ms) but completed and settled normally. It remains in the raw JSON
and three-run medians. Earlier development initialization/device-loss attempts
are not mixed into these accepted results. No moving/edit capture, per-pass GPU
timing, maximum-hitch test or native visual acceptance was performed.

Complete raw per-run data and the reproduction/limitations record are in
`benchmark-results/voxel-t42/summary.json`,
`benchmark-results/voxel-t42/settled-512-summary.json` and its `README.md`.

## Open gates and delivery limits

The declared 1080p/60 FPS, 2020-or-newer 6 GB GTX 1660 / RX 5600-class target,
p95/p99/hitch and memory acceptance remain open. Packed-shadow correctness on
the old-AMD driver, production-streamer/native gameplay, target-device,
long-soak, moving/edit, device-matrix and other external acceptance are not
claimed. No network endpoint, telemetry, public relay, store action,
legal/trademark clearance or public release was used or claimed.

Unrelated `apps/voxel_game/textures.rar`, `test_terrain_gen.cpp`,
`tools/__pycache__/` and `voxel-complete.diff` remain untouched and excluded
from explicit staging.
