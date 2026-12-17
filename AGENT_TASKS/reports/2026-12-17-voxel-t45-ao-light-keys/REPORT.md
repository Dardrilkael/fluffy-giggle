# Voxel T4.5 — AO and smooth-light mesh keys

Date: 2026-12-17
Base: `4692e69c3` (`voxel: add device-local upload arenas`)
Status: implementation, focused CPU/real-GPU verification, complete Debug gate and final Release measurements complete; declared-target, regression-attribution and external acceptance remain open

## Scope and architecture

T4.5 bakes four-corner ambient occlusion into the existing CPU mesher, carries
AO and reserved light through the unchanged 12-byte packed vertex, and makes
complete AO/light signatures part of greedy compatibility. It also shades AO
in the packed terrain fragment variants. Actual light storage/propagation is
Phase 5 scope: the light byte remains zero and is not consumed by the shader.

No public struct layout or function signature changed. `CpuMeshVertex` is
app-private and gains trailing AO/light bytes; `ws::ui::r3d::VoxelVertex` already
reserved those positions. Only comments changed in the public renderer header.
Vulkan, VMA and driver details remain private to ws libs.

### Four-corner probes and merge keys

For each visible source face, the exterior cell is the owner plus its face
normal. In the mesher's existing `00,10,11,01` tangent order, each corner probes
its side cells at exterior ±U and ±V and its diagonal at exterior ±U ±V.
`BlockDef::occludes` determines occlusion, so glass, leaves, ice and liquid do
not darken a face like opaque blocks. With both sides blocked the corner is
AO0; otherwise:

```text
AO = 3 - side_u - side_v - diagonal
```

Probes remain on the exterior plane and move at most one cell along either
tangent. The existing one-cell snapshot halo therefore covers section faces,
edges, corners and vertical boundaries without a larger snapshot.

Every visible source face receives a `FaceLighting` value: four AO bytes and
four reserved-light bytes. Nonuniform source signatures remain 1×1 quads.
Uniform signatures merge only when tile, render class and all four AO/light
corner values match. This avoids repeating a per-cell gradient over a larger
quad where its interpolation would not be bilinearly equivalent. Equal
nondefault uniform signatures can still merge, and flat AO3/light0 planes retain
exact old positions, UVs and greedy geometry.

`pack_voxel_mesh` now preserves the CPU AO/light bytes instead of replacing
them with constants. Position/UV/normal validation and packed offsets are
unchanged. Light above zero is accepted as reserved data for merge-key tests
but remains unshaded.

### Edit dependency expansion

AO depends on diagonal chunks and adjacent vertical sections, not just the
owning section and six face-adjacent neighbors. `mesh_sections_for_edit` maps
all 27 cells in `(x±1,y±1,z±1)` to unique resident chunk/section addresses,
rejects invalid vertical sections and absent horizontal chunks, deduplicates
and returns deterministic dy/dz/dx order. `Session::note_edit_around` queues
those sections through the existing edit drain. `World::set_block` and loading
policy are unchanged; an unloaded neighbor meshes when loaded.

### Packed shading and generic compatibility

Packed `voxel.vert` writes `vec4(rotate(normal), float(ao))` to the existing
location-0 varying `v_normal_ao`; `mesh.frag` reads xyz as the normal and w as
AO only under `WS_VOXEL_ATLAS`. Generic meshes retain their location-0 `vec3`
normal and use `ao = 1`.

Packed albedo lighting is multiplied by:

```text
0.45 + 0.55 * clamp(AO, 0, 3) / 3
```

AO3 is unchanged, AO0 retains 45%, and the highlight remains added separately.
Light is deliberately not read. Standalone packed reference tiles can use the
same gutter-derived LOD ceiling as generic references when columns/tile pixels
are zero; fully zero metadata retains automatic LOD. This supports an AO-aware
packed atlas/standalone comparison without changing ordinary generic sampling.

The initial separate location-4 AO varying repeatedly lost the old-AMD device
in extended streaming. Folding AO into normal w removed that separate varying
and allowed the complete final benchmark sequence to finish. The investigation
and rejected captures are documented below; the driver's internal cause is not
claimed.

## Focused verification

Final commands, after the explicit final shader regeneration and complete
Debug build:

```powershell
. .\tools\dev-shell.ps1
build/debug/bin/test_voxel_logic.exe
build/debug/bin/test_ui_mesh.exe
$env:WS_UI_GPU_TESTS = 'ON'
build/debug/bin/test_ui_mesh_gpu.exe
$env:WS_VOXEL_GPU_TESTS = 'ON'
build/debug/bin/test_voxel_frame_gpu.exe
$env:WS_VOXEL_GPU_FORCE_CHUNKED = '1'
build/debug/bin/test_voxel_frame_gpu.exe
```

Results:

- `test_voxel_logic`: **86/86 cases and 618,020/618,020 assertions passed**, zero
  skipped. New coverage includes packed AO/light preservation, isolated-block
  goldens and snapshot/direct equality, hand-derived AO0–AO3 configurations,
  transparent/non-occluding probes, negative section origins and corner halos,
  exact flat-plane positions/UVs, gradient splitting, equal uniform nondefault
  merging, synthetic reserved-light keys and diagonal/vertical edit expansion.
  Edit cases cover eight unique sections at positive and negative boundaries,
  interior/edge edits and six remaining sections after one neighbor unload.
- `test_ui_mesh`: **29/29 cases and 4,356/4,356 assertions passed**, zero
  skipped. Existing stale-handle/drop-safe warnings are intentional coverage.
- `test_ui_mesh_gpu`: **14/14 cases and 447/447 assertions passed**, zero
  skipped, on the AMD Radeon R7 200 Series. The new packed AO case compares
  AO0/AO1/AO2/AO3 against the calculated attenuation within one output-channel
  LSB in both texture tiers and requires AO3/light255 to equal AO3/light0
  exactly.
- Application GPU default tier: **5/5 cases and 3,859/3,859 assertions passed**,
  zero skipped. Forced chunked tier: **5/5 cases and 3,864/3,864 assertions
  passed**, zero skipped. Default used bindless update-after-bind; forced mode
  explicitly reported chunked tables.
- Generic/packed AO3 cubes remain byte-exact for UV repeats 1, 2, 16, 64 and
  255. Mixed-tile checks remain byte-exact. The AO-aware packed atlas/standalone
  real-world comparison differs in **41 bytes with maximum channel delta 1** in
  both tiers. The application-frame horizon/turn and deterministic replacement
  failure cases still pass.

The real-world reference was changed from generic `Vertex3D` to packed
same-tile standalone runs because generic vertices have no AO channel. The
reference rebuilds the same production source geometry, packs it, preserves
positions/UVs/faces/AO/light and section transforms, and splits only maximal
same-tile runs. It is therefore an AO-capable sampling comparison, not an
attempt to make generic geometry emulate AO. Before this correction the
comparison failed with 11,267 differing bytes and maximum channel delta 94;
that result was a reference-interface mismatch, not accepted visual evidence.

The `#6005` messages in the application GPU logs are the existing intentional
upload-boundary failure injection. The suite completes successfully; they are
not unexpected allocator failures. Khronos validation is unavailable on this
host and the suites explicitly print that its zero validation count proves
nothing. No images were inspected.

Development also corrected test-authoring issues without weakening production
assertions: separate `CAPTURE` arguments avoid the MSVC macro warning-as-error;
golden helpers copy quads out of temporary meshes rather than retaining dangling
pointers; the uniform-AO fixture uses parallel walls that genuinely produce
equal AO1 signatures; the unloaded-neighbor expectation is six sections; and
flat-plane golden coordinates/UVs match the existing tangent convention.

## Shader generation and complete Debug gate

The final shared-varying shader was explicitly regenerated and the Release game
rebuilt before any accepted final capture:

```powershell
. .\tools\dev-shell.ps1
cmake --build --preset release --target ws_ui_regen_shaders
cmake --build --preset release --target voxel_game
```

A normal build once reported no work after the shared-varying source edit, so
captures before that explicit regeneration were rejected as final evidence.
Running regeneration and checking in one Ninja invocation also allowed an
earlier freshness check to race a partially regenerated header. Final checking
was therefore a separate completed invocation:

```powershell
cmake --build --preset debug --target ws_ui_check_shaders
```

It used pinned glslang **16.6.0** and reported both `spirv.h` and
`mesh_spirv.h` **IN SYNC** with every current shader source.

The final complete Debug gate was:

```powershell
. .\tools\dev-shell.ps1
cmake --preset debug
cmake --build --preset debug --parallel 4
ctest --preset debug --output-on-failure
```

It completed successfully:

```text
100% tests passed, 0 tests failed out of 2638
Total Test time (real) = 1178.39 sec
```

Test 1, `check_deps`, passed in **16.52 seconds**. The complete gate is
**2,638/2,638 passed**, including the dependency-leak rule. No red suite was
pushed. Real-GPU opt-in results are listed separately above and are not inferred
from ordinary CTest.

## Release performance record

The final shared-varying Release executable ran the fixed-seed/fixed-camera
compatibility-world protocol with shadows off and immediate present/vsync off.
The host is Windows 10 Home 19045, i3-9100F, AMD Radeon R7 200 Series, driver
`27.20.1034.6`; captures requested 1920×1080 and used a 1920×1061 framebuffer.
This is regression evidence, not declared-target acceptance.

```powershell
apps/voxel_game/benchmarks/capture_scale.ps1 -Runs 3 -OutputDirectory "build/release/voxel-t45-standard-shared-varying"
apps/voxel_game/benchmarks/capture_scale.ps1 -Distances 512 -Runs 3 -Seconds 83 -OutputDirectory "build/release/voxel-t45-settled-512-final-v2"
python apps/voxel_game/benchmarks/summarize_scale.py build/release/voxel-t45-standard-shared-varying benchmark-results/voxel-t45/summary.json
python apps/voxel_game/benchmarks/summarize_scale.py build/release/voxel-t45-settled-512-final-v2 benchmark-results/voxel-t45/settled-512-summary.json
```

Three runs per distance/protocol produced twelve accepted captures: nine
standard and three extended. Standard runs are 23 seconds; extended runs are
83 seconds. No build or performance-heavy test ran concurrently. Every accepted
capture has complete markers and no stderr error lines.

All values below compare T4.4 to T4.5 using medians of three per-run nearest-
rank percentiles, in milliseconds. Full p50/p95/p99 tables, ranges, uploads,
memory and interpretation are in `benchmark-results/voxel-t45/README.md` and
its JSON summaries.

| Distance / capture | Settled final 5 s | Draws | Update p95 | Wall p95 | GPU p95 |
|---|---|---:|---:|---:|---:|
| 128 / 23 s | yes | 217 -> 217 | 2.715 -> 0.901 (-66.81%) | 5.491 -> 4.380 (-20.23%) | 3.892 -> 4.071 (+4.60%) |
| 256 / 23 s | yes | 744 -> 744 | 5.347 -> 6.947 (**+29.92%**) | 7.731 -> 8.538 (**+10.44%**) | 4.647 -> 5.221 (**+12.35%**) |
| 512 / 23 s | **no** | 2,283 -> 2,347 | 17.318 -> 17.067 (-1.45%) | 19.070 -> 18.728 (-1.79%) | 6.195 -> 8.292 (**+33.85%**) |
| 512 / 83 s | yes | 2,740 -> 2,740 | 17.522 -> 17.282 (-1.37%) | 19.496 -> 19.089 (-2.09%) | 6.990 -> 9.528 (**+36.31%**) |

Every p95 regression over 5% is explicitly retained:

- Settled 256 regresses update/wall/GPU p95. New GPU p95 is tightly grouped at
  5.220–5.222 ms above the old 4.611–4.651 ms; new update/wall values lie within
  wide old run ranges. Visible triangles rise 108.79%, and tail update/draw
  submission rise with zero tail jobs/uploads. No per-stage GPU attribution is
  inferred from whole-buffer timestamps.
- Standard 512 GPU p95 regresses 33.85%, with 8.285–8.294 ms new versus
  6.192–6.197 ms old. It remains a different streaming transient: final draws
  rise 2,283 -> 2,347, visible sections 1,113 -> 1,141, measured packed uploads
  50,074,704 -> 102,649,104 bytes and mesh jobs 5,312 -> 5,360. It is not a
  settled like-for-like comparison.
- Settled 512 retains 2,740 draws, 1,323 visible sections and 8,792 mesh
  records, while triangles rise 682,486 -> 1,404,392 (+105.78%). New GPU p95
  9.527–9.529 ms exceeds old 6.988–7.008 ms in every run. AO shading and extra
  rasterized geometry are the measured workload changes; no narrower internal
  GPU cause is claimed. Update/wall p95 improve slightly; the production
  frame-time gate remains open for declared-target hardware.
- Settled 128 GPU p95 rises only 4.60%, below the 5% reporting threshold, while
  GPU p50 rises 11.55%; that small-scene cost is still documented.

The corresponding GPU p99 regressions at 256, transient 512 and settled 512 are
+12.21%, +34.24% and +35.82%. Update/wall p99 improve at every distance in this
sequence. These are percentile samples, not a maximum-hitch guarantee.

### Mesh size, meshing, uploads and memory

| Startup common region | T4.1 | T4.4 | T4.5 | T4.4 -> T4.5 |
|---|---:|---:|---:|---:|
| CPU meshing | 1,681.30 ms | 1,764.61 ms | 2,190.97 ms | +24.16% |
| Upload time | 49.00 ms | 72.24 ms | 116.86 ms | +61.77% |
| Actual vertex/index bytes | 10,590,144 generic | 5,016,384 packed | 10,638,072 packed | +112.07% |
| Generic bytes for same topology | 10,590,144 | 10,590,144 | 22,458,152 | +112.07% |

Against T4.1, startup meshing rises 30.31% and actual bytes rise only 0.45%:
the additional AO-preserving quads offset most of the packed-format saving.
Packed T4.5 still uses 52.63% fewer bytes than generic storage of **its own**
topology. Settled 512 measured-window packed uploads rise 64,758,312 ->
131,038,272 bytes (+102.35%) across 6,782 -> 6,766 mesh jobs. Zero idle uploads
remain proven in the settled tail and unit tests.

| Distance / capture | Peak private T4.4 -> T4.5 | Change | Peak working-set change |
|---|---:|---:|---:|
| 128 / 23 s | 197.699 -> 206.281 MiB | +4.34% | +8.64% |
| 256 / 23 s | 403.402 -> 463.453 MiB | +14.89% | +32.05% |
| 512 / 23 s, transient | 660.070 -> 901.461 MiB | +36.57% | +52.02% |
| 512 / 83 s | 742.867 -> 1,288.988 MiB | +73.52% | +52.75% |

These are whole-process samples, not dedicated VRAM. The larger mesh/cache/
staging footprint is retained as a cost; unchanged draw count is not presented
as a memory or performance win.

## Device-loss investigation and rejected evidence

Four extended attempts with a separate location-4 AO varying were rejected and
contribute no accepted timing sample:

| Capture | Last actual row | Terminal evidence |
|---|---:|---|
| `voxel-t45-settled-512-final` | 28 s | arena queue-submit failure, then `vkAcquireNextImageKHR` `VkResult -4` |
| `voxel-t45-settled-512-rerun` | 26 s | failed arena submissions, then `vkQueueSubmit` `VkResult -4` |
| `voxel-t45-no-ao-diagnostic` | incomplete | fragment AO forced to 1 but separate varying retained; failed arena submissions and `vkQueueSubmit` `VkResult -4` |
| `voxel-t45-settled-512-restored` | 24 s | failed arena submissions, then `vkQueueSubmit` `VkResult -4` |

`VkResult -4` is `VK_ERROR_DEVICE_LOST`. The failing arena call is an observed
failure site, not proof of an arena lifetime defect. `BufferArena` fencing and
submission, the suballocator, renderer retirement/compaction and mesh record-time
buffer/offset snapshots were inspected without establishing a root cause.
Windows events did not establish a corresponding display-driver/TDR event. No
TDR, OOM, compiler defect or allocator bug is asserted as proven.

Two controlled successful completions isolated the failure from host/workload
volume:

1. A clean Release export of committed T4.4 ran through a repository-relative
   `-Executable` path and completed the current-host 83-second protocol in
   `build/release/voxel-t44-current-host-diagnostic/`: 2,740 draws, 682,360
   triangles, 8,792 mesh records, 1,323 visible sections and no errors. Its
   final update/wall/GPU p95 values were 9.765/13.130/7.174 ms. This is a
   completion control, not a replacement for the official three-run baseline.
2. A temporary T4.5 build retained AO-aware geometry and uploads but restored
   the T4.4-compatible packed shader interface. It completed in
   `build/release/voxel-t45-t44-interface-diagnostic/`: 2,740 draws, 1,404,546
   triangles, 8,792 records, 1,323 sections and no errors. Its final
   update/wall/GPU p95 values were 25.829/28.085/10.034 ms. It is isolation
   evidence only, not final AO-shaded performance evidence.

The final implementation instead carries AO in the existing normal varying's
`w`. One extended smoke completed, followed by all nine standard and all three
extended final captures. The earlier `voxel-t45-standard-final` measurements
predate explicit final regeneration and are superseded. An attempted absolute
external executable path also failed before launch because the wrapper applies
`Join-Path $repoRoot $Executable`; rerunning with a repository-relative path
fixed the diagnostic invocation. That path-resolution failure launched no game
and produced no benchmark evidence.

This establishes a practical interface-specific workaround on the old-AMD
reference host, not a proven internal driver mechanism. The source comment
retains the compatibility constraint.

## Open evidence and scope boundary

T4.5 meets its CPU AO/light-key, edit-invalidation, packed-shading and measured
regression-documentation scope. It is **not** a uniform optimization and does
not satisfy or replace the production frame-time gate. Follow-up rendering work
must account for the 105.78% settled-512 triangle increase, 36.31% GPU p95
regression, doubled startup/upload volume and 73.52% peak-process-memory rise.
Culling/LOD should be measured against this new AO-aware geometry rather than
assuming the old T4.4 costs.

Phase 5 must implement actual light storage, propagation and shading. Moving/
edit workloads, per-pass GPU attribution, packed-shadow correctness on the old
AMD driver, production-streamer/native gameplay review and dedicated VRAM
measurement remain open. The declared 1080p/60 FPS, 2020-or-newer 6 GB GTX 1660
/ RX 5600-class target, its p95 <=16.7 ms / p99 <=25 ms / no >50 ms hitch gate,
native pointer/gamepad/audio/accessibility review, long-soak and device-matrix
evidence remain external. No hardware, interactive, validation or other external
acceptance is inferred from these tests. No store, public telemetry, public relay
or external legal action was attempted.
