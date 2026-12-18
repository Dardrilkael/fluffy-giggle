# Voxel T4.6 — measured section culling

Date: 2026-12-18
Base: `48962f076` (`voxel: bake AO into terrain mesh keys`)
Status: implementation, focused CPU/real-GPU verification, complete Debug gate and final Release measurements complete; declared-target/external acceptance remains open

## Scope and architecture

T4.6 retains section-level frustum culling and adds deterministic flood-fill
visibility for enclosed scenes. Worker jobs reduce each immutable section
snapshot to connected non-occluding components, the six boundary faces each
component touches, and the face-to-face connections through those components.
The owner thread floods that compact metadata from the camera section. Opaque,
cutout and liquid classes share one section answer; a section may be removed
only after frustum culling and a complete successful flood.

No Vulkan, indirect-draw or third-party API was added. All changes are
app-private apart from appended benchmark CSV fields and benchmark-script
controls. The normal world draw sites pass the session world explicitly;
existing renderer comparisons that omit it retain occlusion-off behavior.

### Conservative connectivity and bounded scratch

`chunk_occlusion.hpp` classifies each of the 16×64×16 cells exactly once. Its
fixed-size state and index queue hold one section (16,384 cells), and an open
cell is admitted at most once. Transparent and other non-occluding cells
participate in the flood just like air. A solid frontier section is reached and
remains visible, but has no connection through itself.

Each section has at most seven entry states: six faces plus the camera entry.
Different entry faces are visited independently because they can belong to
different components. The camera section conservatively uses every component
that touches a boundary. Subsequent sections propagate only through components
connected to the actual entry face. The frame queue retains capacity; epoch
marks avoid allocating a visited set per frame, including explicit reset on
64-bit epoch wrap.

A missing camera section or any reached missing neighbor rejects the whole
flood. A non-finite/out-of-range camera position or an occluding camera cell
also falls back. Every fallback explicitly clears the preceding frame's
occlusion bits and restores exact frustum-only rendering rather than retaining
stale culling.

Automatic mode skips flooding when the camera section exposes sky and all four
lateral faces. This `exposed` policy is a measured workload heuristic, not an
occlusion verdict. Enclosed scenes run the flood; exposed terrain retains
frustum-only rendering.

### Geometry/metadata lifetime

Meshing and visibility consume the same immutable snapshot. Async results carry
both; synchronous rebuild takes one snapshot and uses it for both. Metadata is
stored in `std::map`, whose nodes remain stable until erasure. A chunk-class
mesh stores a pointer to its map-owned `SectionVisibility` node.

A replacement is committed only after every new GPU class has been created.
The old geometry and metadata remain intact on conversion/upload failure. On
success, old meshes are retired, metadata is assigned in its stable node, and
all replacement classes receive links before their contiguous run is appended.
Applying a completed flood therefore needs no per-section map lookup. Unload
erases mesh records before their metadata nodes; full teardown clears meshes
before the map. A null metadata link is conservatively unreached.

## Focused verification

Final focused commands were run after the final stable-metadata-link source was
built:

```powershell
. .\tools\dev-shell.ps1
build/debug/bin/test_voxel_logic.exe
$env:WS_VOXEL_GPU_TESTS = 'ON'
build/debug/bin/test_voxel_frame_gpu.exe
$env:WS_VOXEL_GPU_FORCE_CHUNKED = '1'
build/debug/bin/test_voxel_frame_gpu.exe
```

Results:

- `test_voxel_logic`: **91/91 test cases and 618,086/618,086 assertions
  passed**, zero skipped.
- Real-GPU default texture tier: **6/6 cases and 3,888/3,888 assertions
  passed**, zero skipped, on the AMD Radeon R7 200 Series.
- Genuinely forced chunked tier (`WS_VOXEL_GPU_FORCE_CHUNKED=1`): **6/6 cases
  and 3,894/3,894 assertions passed**, zero skipped; the log explicitly reports
  `texture tier: chunked tables`.

CPU coverage includes air, solid and transparent sections; straight, bent,
disconnected and vertical tunnels; enclosed, leaky and solid-frontier sections;
independent entry-face paths; vertical connectivity; disabled, exposed and
blocked-camera fallback; pending neighbors; epoch wrap; and retained queue
capacity. The first authoring attempt used `WS_VOXEL_TEST_CHUNKED=1`, which the
test does not read and therefore repeated the default tier. It was not counted
as chunked evidence; the real forced-chunked result above is the accepted one.

The sealed GPU fixture fills section `{8,0,8}` with stone, carves a 3×3×3 room
around `{136,32,136}`, and places the camera inside away from section borders.
With occlusion disabled the status is `disabled`. With it enabled the flood is
`complete`, exactly one section is visited and visible, culled sections are
nonzero, and draw calls fall. Occlusion-off and occlusion-on RGBA vectors are
exactly equal.

The test then carves a tunnel toward +X, unloads the reached neighbor's
geometry/metadata, and requires a complete-to-pending transition. Status
becomes `pending_neighbor`, visited/culled counts return to zero, draw calls
and visible sections exactly match frustum-only rendering, and pending/off RGBA
vectors are exactly equal. Existing `#6005` messages are intentional upload
failure injection, not an unexpected allocator error.

Khronos validation is unavailable on this host. No images were inspected; the
GPU checks use programmatically read RGBA values and renderer counters.

## Complete Debug gate

Commands:

```powershell
. .\tools\dev-shell.ps1
cmake --build --preset debug
ctest --preset debug --output-on-failure
```

The first complete run built successfully and ran **2,644** tests. `check_deps`
passed, but CTest exited 8 with one failure outside this app-only change:

```text
1427 - physics (Failed)
steady-state stepping allocates zero C++ heap
CHECK( allocation_count() - before == 0 )
values: CHECK( 4 == 0 )
99% tests passed, 1 tests failed out of 2644
```

No T4.6 source touches `libs/physics`. The focused existing physics suite was
then repeated without rebuilding:

```powershell
ctest --preset debug -R "^physics$" --output-on-failure --repeat until-fail:5
```

All five repetitions passed (**5/5 runs**, 115.92 seconds total), establishing
that the observed allocation assertion is intermittent rather than a stable
T4.6 regression. The initial red run is not represented as green.

The second complete run passed `check_deps` in 17.75 seconds and the voxel GPU
suite, but exited 8 with four different failures in 1,224.19 seconds:

- `ui_mesh_gpu` cases 676–678 each failed during setup with pipeline/upload
  `VkResult -4`; the next eleven GPU cases then passed. This is the same old
  reference driver's already-open extended-reliability concern, not a claim
  about a root cause.
- `ai_gen_trainer_smoke` expected an interrupted/resumed run at two epochs but
  the child completed 17 epochs before interruption. It is a timing-sensitive
  existing smoke path outside the T4.6 change set.

The exact failed set was rerun without rebuilding:

```powershell
ctest --preset debug --output-on-failure --rerun-failed
```

All **4/4 passed in 3.01 seconds**. This records the transient failures but does
not replace the required fresh complete green gate below.

The third complete run passed `check_deps` in 2.25 seconds and all voxel GPU
cases, but exited 8 after 1,187.18 seconds with one different failure:

```text
243 - jobs.submit: happy paths, wait, take, ids (Failed)
libs/jobs/tests/test_jobs.cpp(162): CHECK( h.busy() )
values: CHECK( false )
99% tests passed, 1 tests failed out of 2644
```

The submitted trivial job had already become non-busy before the immediate
assertion. No T4.6 source touches `libs/jobs`. The exact failed test was then
repeated without rebuilding:

```powershell
ctest --preset debug --output-on-failure --rerun-failed --repeat until-fail:10
```

All **10/10 repetitions passed in 0.41 seconds**. As with the preceding
attempts, this focused result records the intermittent failure but is not a
replacement for a complete green run.

The fourth fresh complete run then passed:

```text
1/2644 - check_deps: Passed (1.91 sec)
100% tests passed, 0 tests failed out of 2644
Total Test time (real) = 1098.00 sec
```

This is the required complete green Debug gate, including `check_deps` and the
voxel GPU suite. The preceding red attempts and focused repetitions remain
recorded above; none is represented as the green gate.

## Release benchmark protocol

All final accepted captures came from the same final stable-link Release game.
The fixed protocol uses seed `0xC0FFEE` (`12648430`), fixed camera,
compatibility world, shadows off, immediate presentation/vsync off, and a
requested 1920×1080 window (actual framebuffer 1920×1061). Standard groups use
23 seconds (three warm-up plus 20 measured); settled 512 groups use 83 seconds
(three warm-up plus 80 measured). Each accepted group contains three runs per
listed distance.

Reference host: Windows 10 Home 19045, Intel i3-9100F, AMD Radeon R7 200
Series, driver `27.20.1034.6`. This is regression evidence only, not execution
on the declared 2020-or-newer 6 GB GTX 1660 / RX 5600-class target. No build or
performance-heavy test ran concurrently with an active capture.

Reproduction commands for the six accepted groups:

```powershell
& .\apps\voxel_game\benchmarks\capture_scale.ps1 -Distances 128,256,512 -Runs 3 -Occlusion auto -Scene terrain -OutputDirectory benchmark-results/voxel-t46/pointer-terrain-auto
& .\apps\voxel_game\benchmarks\capture_scale.ps1 -Distances 128,256,512 -Runs 3 -Occlusion off -Scene sealed -OutputDirectory benchmark-results/voxel-t46/pointer-sealed-off
& .\apps\voxel_game\benchmarks\capture_scale.ps1 -Distances 128,256,512 -Runs 3 -Occlusion auto -Scene sealed -OutputDirectory benchmark-results/voxel-t46/pointer-sealed-auto
& .\apps\voxel_game\benchmarks\capture_scale.ps1 -Distances 512 -Runs 3 -Seconds 83 -Occlusion auto -Scene terrain -OutputDirectory benchmark-results/voxel-t46/pointer-settled-terrain-auto
& .\apps\voxel_game\benchmarks\capture_scale.ps1 -Distances 512 -Runs 3 -Seconds 83 -Occlusion off -Scene sealed -OutputDirectory benchmark-results/voxel-t46/pointer-settled-sealed-off
& .\apps\voxel_game\benchmarks\capture_scale.ps1 -Distances 512 -Runs 3 -Seconds 83 -Occlusion auto -Scene sealed -OutputDirectory benchmark-results/voxel-t46/pointer-settled-sealed-auto

python apps/voxel_game/benchmarks/summarize_scale.py benchmark-results/voxel-t46/pointer-terrain-auto benchmark-results/voxel-t46/pointer-terrain-auto-summary.json
python apps/voxel_game/benchmarks/summarize_scale.py benchmark-results/voxel-t46/pointer-sealed-off benchmark-results/voxel-t46/pointer-sealed-off-summary.json
python apps/voxel_game/benchmarks/summarize_scale.py benchmark-results/voxel-t46/pointer-sealed-auto benchmark-results/voxel-t46/pointer-sealed-auto-summary.json
python apps/voxel_game/benchmarks/summarize_scale.py benchmark-results/voxel-t46/pointer-settled-terrain-auto benchmark-results/voxel-t46/pointer-settled-terrain-auto-summary.json
python apps/voxel_game/benchmarks/summarize_scale.py benchmark-results/voxel-t46/pointer-settled-sealed-off benchmark-results/voxel-t46/pointer-settled-sealed-off-summary.json
python apps/voxel_game/benchmarks/summarize_scale.py benchmark-results/voxel-t46/pointer-settled-sealed-auto benchmark-results/voxel-t46/pointer-settled-sealed-auto-summary.json
python benchmark-results/voxel-t46/compare.py
```

The capture script preserves/restores `WS_VOXEL_OCCLUSION` and
`WS_VOXEL_BENCH_SCENE`. Appended CSV fields report actual status, visited and
culled counts; old pre-T4.6 CSVs remain readable with disabled/zero defaults.
PowerShell converted a nested `-File` invocation's `-Distances 128,256,512` to
`128256512`, so the final captures invoke the script directly as above.

Every terrain capture ends in `exposed`, sealed-off ends in `disabled`, and
sealed-auto ends in `complete` with one visited section and one draw. Sealed
128/256 cull 103/361 frustum-visible sections; settled sealed-auto 512 culls
1,340. The sealed fixture leaves the rest of the compatibility world resident,
so this removes real geometry rather than benchmarking an empty world.

## Measured results

Medians of three runs; values are milliseconds. Complete p50/p95/p99 data,
per-run ranges, upload and memory figures are in
`benchmark-results/voxel-t46/README.md` and its JSON summaries.

| Group | Distance | Draws | Triangles | Update p95 | Wall p95 | GPU p95 |
|---|---:|---:|---:|---:|---:|---:|
| Terrain auto | 128 | 217 | 122,636 | 1.941 | 5.462 | 4.073 |
| Terrain auto | 256 | 744 | 371,366 | 10.653 | 12.200 | 5.299 |
| Terrain auto transient | 512 | 1,940 | 996,124 | 22.398 | 23.897 | 7.451 |
| Sealed off | 128 | 226 | 128,934 | 2.243 | 7.736 | 4.232 |
| Sealed auto | 128 | 1 | 460 | 1.555 | 3.489 | 2.132 |
| Sealed off | 256 | 765 | 382,652 | 8.872 | 10.356 | 5.465 |
| Sealed auto | 256 | 1 | 460 | 2.957 | 3.856 | 2.132 |
| Sealed off transient | 512 | 1,994 | 1,034,438 | 23.955 | 25.680 | 7.892 |
| Sealed auto transient | 512 | 1 | 460 | 26.162 | 26.897 | 4.147 |
| T4.5 settled terrain | 512 | 2,740 | 1,404,392 | 17.282 | 19.089 | 9.528 |
| T4.6 settled terrain auto | 512 | 2,740 | 1,404,486 | 20.023 | 21.938 | 9.572 |
| Settled sealed off | 512 | 2,775 | 1,428,192 | 32.040 | 35.401 | 9.912 |
| Settled sealed auto | 512 | 1 | 460 | 30.705 | 32.079 | 4.147 |

Standard 512 is still streaming. Its completed geometry and GPU workload are
not a like-for-like occlusion comparison; the settled 83-second groups remove
that ambiguity. Settled terrain T4.5/T4.6 draw counts are equal and triangles
differ by only 94 in the medians, consistent with a streaming snapshot detail,
not an asserted occlusion saving.

### Every available p95 regression over 5%

Positive values are regressions. T4.6 terrain is compared with AO-aware T4.5,
not an older geometry baseline; sealed automatic is compared with the matching
sealed-off capture.

| Comparison | Distance | Update p95 Δ | Wall p95 Δ | GPU p95 Δ |
|---|---:|---:|---:|---:|
| Terrain vs T4.5 | 128 | **+115.43%** | **+24.70%** | +0.05% |
| Terrain vs T4.5 | 256 | **+53.35%** | **+42.89%** | +1.49% |
| Terrain transient vs T4.5 | 512 | **+31.24%** | **+27.60%** | -10.14% |
| Sealed auto vs off | 128 | -30.67% | -54.90% | -49.62% |
| Sealed auto vs off | 256 | -66.67% | -62.77% | -60.99% |
| Sealed transient auto vs off | 512 | **+9.21%** | +4.74% | -47.45% |
| Settled terrain vs T4.5 | 512 | **+15.86%** | **+14.92%** | +0.46% |
| Settled sealed auto vs off | 512 | -4.17% | -9.38% | -58.16% |

Relevant p99 regressions are retained rather than hidden by p95: terrain
standard 128 update/wall +70.22%/+36.33%, 256 +79.08%/+70.61%, transient 512
+41.27%/+37.21%; sealed transient 512 +41.51%/+40.75%; settled terrain
+62.48%/+60.62%. Full p99 values and all other deltas are in the benchmark
README.

The exposed policy avoids adding frame-flood work to terrain, but worker
visibility construction and the larger renderer state are not free. Settled
terrain startup meshing rises 2,190.97 → 2,827.30 ms (**+29.04%**) including
worker visibility reduction. The reference-host CPU p95/p99 regressions remain
unresolved and are not explained away as proven noise. Peak private process
memory changes 1,288.99 → 1,290.5 MiB (**+0.12%**); this is not VRAM evidence.

Transient sealed 512 retains update p95 and large update/wall p99 regressions
despite much lower GPU time. Settled sealed p95 CPU run ranges also overlap
widely. Automatic occlusion is nevertheless retained for enclosed scenes
because standard 128/256 win across p95 and settled wall/GPU/steady-tail results
win:

| Settled sealed last-five-second mean | Off | Auto | Delta |
|---|---:|---:|---:|
| Update | 14.378 ms | 10.856 ms | -24.50% |
| Wall | 16.867 ms | 11.409 ms | -32.36% |
| Draw submission | 2.413 ms | 0.874 ms | -63.79% |
| GPU | 9.816 ms | 2.132 ms | -78.28% |

This is not described as a uniform optimization. Isolation of reference-host
CPU tails and moving/edit workloads remains open.

## Indirect-draw decision

No GPU-driven indirect draws were added. After stable metadata links removed
frame-loop map lookups, settled terrain tail draw submission is 2.113 ms
against 11.750 ms update time. Settled sealed-auto tail draw submission is
0.874 ms against 10.856 ms update time and submits one draw. Draw submission is
therefore not the remaining top cost in the decisive enclosed capture, so the
T4.6 precondition for indirect draws is not met. The captures do not prove that
removing map lookups alone caused any timing improvement.

## Rejected and incomplete evidence

- `rejected-incomplete-sealed-auto-128-run2`: older final-labelled run stopped
  after measured second 10 without percentile/done markers. It was rerun and
  excluded. Stderr ends with `ui: main_loop returned 0`; no cause is asserted.
- `rejected-device-lost-settled-terrain-auto-run0`: mesh upload / queue
  submission errors and `vkQueueSubmit failed (VkResult -4)`. The complete
  three-run group was recaptured; the failed run was excluded.
- `rejected-device-lost-settled-sealed-auto-run1`: run 0 completed; run 1 failed
  with mesh upload errors and `vkAcquireNextImageKHR failed (VkResult -4)`.
  Runs 1–2 were completed with `-RunOffset 1 -Runs 2`, producing three accepted
  complete runs. The failed run was excluded.
- Earlier `final-*` groups used the older one-map-lookup-per-run executable and
  are superseded diagnostics, not final evidence. All `pointer-*` groups use the
  same final stable-link executable.

The new extended `VkResult -4` failures keep old-reference-driver extended
reliability open. They do not prove a driver, shader, arena or culling root
cause. PowerShell sometimes could not obtain a child exit code, so accepted
captures require complete percentile and `bench: done` markers.

## Documentation and open acceptance

Updated the production plan, voxel architecture, engine roadmap, app README and
`apps/CLAUDE.md`; added the benchmark README/comparison script and this report.
`git diff --check` reports no whitespace errors. Staging is explicit and leaves
`apps/voxel_game/textures.rar`, `test_terrain_gen.cpp`,
`tools/__pycache__/` and `voxel-complete.diff` untouched and unstaged.

Declared-target 1080p/60 FPS execution, p95 ≤16.7 ms, p99 ≤25 ms, no >50 ms
load/save/mesh hitch, packed-shadow correctness on the old AMD reference
driver, production-streamer/native gameplay acceptance, moving/edit and
per-pass GPU attribution, CPU-tail isolation, native pointer/gamepad/audio/
accessibility review, long-soak/device-matrix evidence and dedicated VRAM
measurement remain open. Khronos validation is unavailable. No hardware,
interactive, long-soak, legal, store or other external acceptance is claimed.
