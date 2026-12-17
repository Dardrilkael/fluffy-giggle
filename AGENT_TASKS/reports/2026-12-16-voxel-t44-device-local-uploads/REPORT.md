# Voxel T4.4 — device-local arenas and byte-budgeted uploads

Date: 2026-12-16
Base: `ca18f6089` (`voxel: batch terrain meshes by render class`)
Status: implementation, focused CPU/real-GPU verification, complete Debug gate and Release measurements complete; declared-target, regression-attribution and external acceptance remain open

## Scope and architecture

T4.4 replaces host-visible, one-allocation-per-mesh storage with shared
device-local arena blocks and replaces the application's effective two-result
upload limiter with measured byte/result admission. It preserves T4.2's
12-byte packed terrain vertex and T4.3's at-most-three render classes per
section. Generic 32-byte meshes and their public API remain supported.

### gfx memory profiles and arena

`ws::gfx::BufferMemoryProfile` adds `host_write` and `device_local` to
`BufferDesc`. The new field is trailing and defaulted to `host_write`, so
existing `BufferDesc{size, usage}` callers retain their behavior. Host-write
buffers retain sequential-write/persistent mapping. Device-local buffers use
VMA's automatic usage with an explicit `VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT`
requirement. VMA and all Vulkan types stay private to gfx.

The new Vulkan-free `ws/gfx/buffer_arena.hpp` exposes stable allocation IDs,
shared buffer/offset answers, status-returning initialization/write/compaction,
explicit release/retired-buffer reclamation and statistics. Its defaults are
16 MiB blocks, 1 MiB retained staging, four staging slots and 256-byte
alignment. Mesh blocks carry vertex, index, transfer-source and
transfer-destination usage.

An internal deterministic first-fit suballocator aligns reservations, reuses
holes, coalescing adjacent frees and plans checked relocations without integer
overflow. Fragmentation excludes a free tail in the only block; once another
block exists, that tail is reclaimable storage and participates in compaction
selection. This distinction fixes the case where releasing the last allocation
in a half-empty earlier block otherwise left it resident forever.

Ordinary writes copy separate vertex/index parts into fenced host staging,
record buffer copies plus transfer-write to vertex/index-read barriers and
submit on the render queue. They do not wait for each copy to finish: later
draws on the same queue follow the copies. Staging slots poll fences and wait
only when every slot is pending; oversized writes grow retained staging after
the old fence completes. `vkGetFenceStatus` treats only `VK_SUCCESS` as
complete, `VK_NOT_READY` as pending and other answers as errors.

Compaction relocates live allocations into a fresh device-local block, never
in place over storage referenced by recorded frames. A whole-source barrier
orders prior transfer writes and vertex/index reads before device-to-device
transfer reads; queue order alone is not treated as a memory dependency.
Failed compaction clears its output vectors, destroys the replacement block
and leaves originals live. Suballocation release and whole-buffer destruction
are separate operations; only buffers returned by compaction can be reclaimed
through `reclaim_retired_buffer`. Shutdown requires an idle device. Arena
errors are category `gfx`, append-only codes 504–507.

### r3d binding, retirement and failure behavior

`MeshEntry` owns a stable arena allocation ID. Recorded `MeshCommand`s snapshot
the shared GPU buffer plus vertex/index byte offsets. Main and shadow paths
bind the vertex run at its byte offset and the index run at its separate offset;
mesh-local indices therefore need no draw vertex offset. Both generic and
packed strides keep the immediately following 32-bit index run four-aligned.

Destroy queues only the allocation ID until
`frame_index + kMaxFramesInFlight + 1`. Compacted source buffers use a separate
retirement queue. Automatic compaction is retirement-driven and refuses to run
while allocation retirement is nonempty; idle frames do not scan all blocks.
Relocation updates live entries and command offsets, and the packed shadow path
uses the relocated offsets as well. Failed uploads recycle the mesh slot and
leave no live arena allocation.

Internal-only renderer test seams configure arena dimensions before `init`,
inspect statistics, force compaction and inject failure at a chosen upload
boundary. They are not installed/public ws API. The failure seam exercises the
real replacement/failure path; it does not claim to force actual VMA allocation
exhaustion.

### Application admission and atomic replacement

`AsyncChunkMesher::Entry` now caches a terminal `MeshResult` beside its existing
job and reusable class scratch. `poll_completed` distinguishes no result, a
cached ready result and a consumed terminal failed/cancelled/stale result.
Repeated peeks do not consume geometry. `completed_upload_bytes` inspects the
cached packed payload, and `take_completed` retains its old polling behavior for
existing callers. A same-address request invalidates the cached result and
reuses class vectors as scratch. An unadmitted result stays in the existing
address-keyed entry; no second unbounded completed-result queue or change to
`ws::jobs::JobHandle` was introduced.

`MeshUploadBudget` defaults to 1 MiB per update, 4 MiB maximum carry and eight
integrated results per update. Allowance arithmetic is saturation-safe. The
first result may exceed the remaining byte budget so one oversized section
cannot starve; after admitting it, no further byte-bearing result fits that
update. Stale results consume an integration slot but zero upload bytes. Idle
updates perform no upload even though bounded carry accumulates. Mesh-job
admission (`request_dirty(..., max_jobs = 4)`) remains separate from result
integration. `VoxelRenderer::process_completed` optionally receives the existing
frame-timing accumulator; `main.cpp` uses that path instead of a literal
two-completed-job call.

A replacement reserves scratch/final-vector capacity, packs and creates every
nonempty class into replacement scratch, and destroys only newly created class
meshes if any pack/create fails. The previous section's handles and geometry
remain intact until every replacement class succeeds. Only then are old section
meshes erased/destroyed and the new classes moved into the live vector. A failed
multi-class attempt therefore cannot strand a partial new section, and a later
retry is not permanently wedged.

## Focused verification

```powershell
. .\tools\dev-shell.ps1
cmake --build --preset debug --target test_gfx test_ui_mesh test_ui_mesh_gpu test_voxel_logic test_voxel_frame_gpu
build/debug/bin/test_gfx.exe
build/debug/bin/test_ui_mesh.exe
build/debug/bin/test_voxel_logic.exe
$env:WS_UI_GPU_TESTS = 'ON'
build/debug/bin/test_ui_mesh_gpu.exe
$env:WS_VOXEL_GPU_TESTS = 'ON'
build/debug/bin/test_voxel_frame_gpu.exe
$env:WS_VOXEL_GPU_FORCE_CHUNKED = '1'
build/debug/bin/test_voxel_frame_gpu.exe
```

Results:

- `test_gfx`: **22/22 cases and 162/162 assertions passed**. Coverage includes
  aligned first fit, hole reuse, insufficient-tail refusal, coalescing,
  fragmentation/free-tail accounting, stable compaction plans, overflow guards
  and null-state arena/output clearing.
- `test_ui_mesh`: **29/29 cases and 4,356/4,356 assertions passed**. Its stale
  handle/drop-safe warnings are intentional coverage.
- `test_voxel_logic`: **82/82 cases and 581,457/581,457 assertions passed**.
  New cases cover carry/cap/oversized progress/saturation, cached-ready polling,
  cached replacement invalidation, stale-result retirement and idle updates
  with zero jobs/upload bytes/upload time and bounded carry.
- `test_ui_mesh_gpu`: **13/13 cases and 389/389 assertions passed**, zero
  skipped. Both texture tiers execute inside the suite. Small test arenas force
  growth, staging-slot reuse, nonzero generic/packed offsets, retirement,
  compaction/capacity reduction, relocated shadow drawing and zero idle uploads.
  Packed readback probes all three quad interiors at x=96/160/224, proving both
  blocks and their offsets supply valid geometry.
- Application GPU default tier: **5/5 cases and 3,859/3,859 assertions passed**,
  zero skipped. Forced chunked tier: **5/5 cases and 3,864/3,864 assertions
  passed**, zero skipped. Default used bindless update-after-bind; forced mode
  explicitly required chunked tables.

All real-device runs used the **AMD Radeon R7 200 Series**. The deterministic
replacement-failure case was also run alone: **1/1 case passed, four skipped,
2,655/2,655 assertions passed**. It proves exactly one partial upload occurs,
all old section records/handles survive a forced second-class failure, disabling
injection permits a complete retry, and old handles disappear only after the
successful commit. A subsequent real frame renders without device assertions.
Its expected log is:

```text
[ERROR] [ui] #6005: r3d::create_voxel_mesh - the GPU buffer for the mesh
could not be created (see the log for the allocator's answer) (:0)
```

That message is the intentional upload-boundary injection, not an unexpected
allocator failure or a red test. No claim of real VMA out-of-memory coverage is
made.

The original UI GPU attempt returned zero assertions because this AMD driver
lacks `VK_EXT_headless_surface`. Improved instance diagnostics identified
`vkCreateInstance` `VkResult -7` (`VK_ERROR_EXTENSION_NOT_PRESENT`). Both GPU
harnesses now use a hidden one-pixel Win32 native surface without presenting,
so the real offscreen rendering/readback assertions execute instead of being
reported as rendering evidence from a skip. Khronos validation is unavailable;
the suites print `Khronos validation layer NOT active - the zero below proves
nothing`. No images were inspected.

Development also corrected three test/fixture issues rather than weakening
production assertions: the arena descriptor is now injected before renderer
initialization; multi-block free-tail accounting permits genuine compaction;
and packed pixel probes moved from clear side pixels into the actual
64–255-pixel geometry range. A `static_cast` from `World::load_chunk()`'s
reference return and an assertion against a nonexistent chunk member were
removed during test authoring.

## Complete Debug gate and build anomalies

```powershell
. .\tools\dev-shell.ps1
cmake --preset debug
cmake --build --preset debug
ctest --preset debug --output-on-failure
```

The first combined configure/build invocation returned exit code 255 with
heavily truncated output, so its terminal error was not recovered. Resuming
`cmake --build --preset debug` completed successfully, including the remaining
`ui_gallery`, `glyph_probe` and `schematic_test` links. This is recorded as an
initial invocation anomaly followed by a successful resumed build, not as a
clean single-command build.

The complete CTest invocation exceeded the tool's 600-second foreground window
and continued as a background task. That same run completed successfully:

```text
100% tests passed, 0 tests failed out of 2633
Total Test time (real) = 1174.08 sec
```

Test 1, `check_deps`, passed in **21.13 seconds**. The complete gate is
**2,633/2,633 passed**, including the dependency-leak rule. No red suite was
pushed. Real-GPU opt-in results are listed separately above and are not inferred
from the ordinary CTest configuration.

The Release target then built successfully:

```powershell
. .\tools\dev-shell.ps1
cmake --build --preset release --target voxel_game
```

CMake regenerated after its source glob discovered `buffer_arena.cpp`, and
`bin/voxel_game.exe` linked successfully.

## Release performance record

The final Release executable ran the fixed-seed/fixed-camera compatibility-world
protocol with shadows off and immediate present/vsync off. The host is unchanged:
Windows 10 Home 19045, i3-9100F, AMD Radeon R7 200 Series, driver
`27.20.1034.6`; captures requested 1920×1080 and used a 1920×1061 framebuffer.
This is regression evidence, not declared-target acceptance.

```powershell
apps/voxel_game/benchmarks/capture_scale.ps1 -Runs 3 -OutputDirectory "build/release/voxel-t44-standard-final"
apps/voxel_game/benchmarks/capture_scale.ps1 -Distances 512 -Runs 3 -Seconds 83 -OutputDirectory "build/release/voxel-t44-settled-512-final"
python apps/voxel_game/benchmarks/summarize_scale.py build/release/voxel-t44-standard-final benchmark-results/voxel-t44/summary.json
python apps/voxel_game/benchmarks/summarize_scale.py build/release/voxel-t44-settled-512-final benchmark-results/voxel-t44/settled-512-summary.json
```

Standard runs are 23 seconds (three warm-up + 20 measured); extended 512 runs
are 83 seconds (three warm-up + 80 measured). Three runs per distance/protocol
produced twelve accepted captures. No build or performance-heavy test ran
concurrently with a capture. Every accepted capture completed with no stderr
error lines. PowerShell 5.1 returned no redirected-process `ExitCode`, so the
wrapper required complete percentile and done markers. No accepted capture was
discarded or repeated in this final sequence.

All values below compare T4.3 to T4.4 using medians of three per-run
percentiles, in milliseconds. Full p50/p95/p99 tables, per-run ranges, scenes,
upload accounting, memory and interpretation are in
`benchmark-results/voxel-t44/README.md` and its JSON summaries.

| Distance / capture | Settled final 5 s | Draws T4.3 -> T4.4 | Update p95 | Wall p95 | GPU p95 |
|---|---|---:|---:|---:|---:|
| 128 / 23 s | yes | 217 -> 217 | 1.831 -> 2.715 (**+48.28%**) | 4.510 -> 5.491 (**+21.75%**) | 3.894 -> 3.892 (-0.05%) |
| 256 / 23 s | yes | 744 -> 744 | 6.681 -> 5.347 (-19.97%) | 8.232 -> 7.731 (-6.09%) | 4.648 -> 4.647 (-0.02%) |
| 512 / 23 s | **no** | 2,740 -> 2,283 | 13.224 -> 17.318 (**+30.96%**) | 15.326 -> 19.070 (**+24.43%**) | 6.777 -> 6.195 (-8.59%) |
| 512 / 83 s | yes | 2,740 -> 2,740 | 12.322 -> 17.522 (**+42.20%**) | 14.476 -> 19.496 (**+34.68%**) | 6.972 -> 6.990 (+0.26%) |

Every p95 regression over 5% is explicitly retained:

- Settled 128 regresses update/wall despite zero tail mesh jobs/uploads. Its
  T4.4 update p95 spans 1.850–3.162 ms versus T4.3's 1.829–1.880 ms; wall spans
  5.452–6.406 versus 4.383–4.523 ms. Tail mean update/draw submission instead
  improve 15.04%/18.40%. Existing counters do not locate the intermittent
  owner-thread spikes.
- Settled 512 retains 2,740 draws and 1,323 visible sections, with essentially
  unchanged GPU p50/p95/p99 (-0.09%/+0.26%/+0.27%). Every new update p95
  (17.471–19.349 ms) exceeds the old range (12.167–12.429 ms), and every wall
  p95 (19.371–21.852 ms) exceeds 14.278–14.657 ms. Tail mean update/draw
  submission rises only 5.54%/4.35% and tail uploads are zero, so steady-state
  meshing does not explain the full-window p95 result. Per-mesh submission,
  staging-fence acquisition, result-cache work and automatic compaction are not
  separately timed; none is asserted as the cause.
- Standard 512 remains a different streaming transient. T4.4 integrates 5,312
  versus 3,276 jobs (+62.15%) and 50,074,704 versus 34,253,208 upload bytes
  (+46.19%), yet finishes with 210 fewer visible sections, 457 fewer draws and
  17.13% fewer triangles. Its CPU p95 regressions and GPU improvement are not a
  settled like-for-like comparison.
- Settled 256's update/wall p95 improvement is not a clean universal win:
  update/wall p99 rises 35.16%/27.32%, and p95 ranges are wide (update
  4.732–9.522 ms, wall 6.787–10.813 ms). Tail update/draw submission improves
  14.74%/12.38%, with zero tail uploads and unchanged GPU p95.

The other p99 changes are also retained: 128 update/wall/GPU
+38.53%/+61.06%/-0.41%; standard 512 +38.38%/+31.30%/-10.29%; settled 512
+39.20%/+32.90%/+0.27%. At 256 they are +35.16%/+27.32%/+0.09% as noted above.
No p99 value is treated as a maximum-hitch bound.

Median startup upload time rises at every distance: 56.53 -> 80.49 ms at 128
(+42.38%), 54.04 -> 69.11 ms at 256 (+27.89%), 55.60 -> 71.43 ms in standard
512 (+28.47%) and 53.96 -> 72.24 ms in extended 512 (+33.88%). Startup payload
stays 5,016,384 packed bytes, versus 10,590,144 generic bytes for the same
topology; the controlled 52.63% packing saving remains T4.2's benefit. The
startup timer combines conversion, staging and create/copy submission and cannot
assign its increase to one Vulkan operation.

| Distance / capture | Peak private T4.3 -> T4.4 | Change | Peak working-set change |
|---|---:|---:|---:|
| 128 / 23 s | 229.438 -> 197.699 MiB | -13.83% | +0.47% |
| 256 / 23 s | 307.465 -> 403.402 MiB | +31.20% | -0.21% |
| 512 / 23 s, transient | 637.211 -> 660.070 MiB | +3.59% | -8.28% |
| 512 / 83 s | 711.180 -> 742.867 MiB | +4.46% | +0.36% |

These are whole-process samples including CPU world/cache/staging/runtime
allocations, not dedicated VRAM. Mixed memory directions and all startup costs
remain visible. T4.4 meets its structural storage/admission/atomic-replacement
scope, but it is **not** presented as a uniform performance win or as satisfying
the production frame-time gate.

## Open evidence and scope boundary

Follow-up profiling should separate per-mesh copy submission, staging-fence
acquisition, result-cache integration and automatic compaction; a frame-coalesced
multi-mesh copy batch is a possible investigation, not an implemented claim.
New and pre-existing small/medium-scene update-tail regressions need isolation
with controlled captures rather than inference from whole-command-buffer GPU
timestamps. Moving/edit workload and per-pass GPU attribution also remain open.

The declared 1080p/60 FPS, 2020-or-newer 6 GB GTX 1660 / RX 5600-class target,
its p95 <=16.7 ms / p99 <=25 ms / no >50 ms hitch gate, packed-shadow correctness
on the old AMD driver, production-streamer/native gameplay acceptance, native
pointer/gamepad/audio/accessibility review, long-soak/device-matrix evidence and
dedicated VRAM measurement remain open. No hardware, interactive, validation or
external acceptance is inferred from these tests. No store, public telemetry,
public relay or external legal action was attempted.
