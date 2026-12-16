# Voxel T4.3 — one terrain mesh per render class

Date: 2026-12-15
Base: `801b583f93c5223fbd3da75f9ac9cf9c1d4f1cc8`
Status: implementation, Debug verification and Release measurements complete; declared-target and external acceptance gates remain open

## Scope

Terrain meshing now emits exactly three class-indexed `CpuMeshData` outputs —
opaque, cutout and liquid — including empty classes. World/upload ownership
keeps only nonempty classes, so a section has at most three terrain meshes and
draw calls. The class belongs to the block that owns each face: water is
liquid; glass, leaves and ice are cutout; ordinary solid terrain is opaque.
The class is renderer-independent app vocabulary, not a tile-ID lookup in the
renderer.

Greedy masks are keyed by `(render class, tile)`. Distinct tiles never merge,
and every CPU and packed vertex retains its exact atlas tile. Exact face,
position, normal, UV, index, winding, face/AO/light and section-origin behavior
from T4.2 remains covered. All nonempty replacement classes pack and create
successfully before the previous complete section is retired. Async snapshots,
revision rejection, cancellation, bounded integration and retained scratch
remain unchanged in policy.

The packed 12-byte vertex, generic 32-byte vertex, 128-byte `MeshPush`,
96-byte `ShadowPush`, explicit mesh family handles and existing generic APIs
remain intact. Buffers remain host-visible with one allocation per mesh. This
task implements no T4.4 device-local buffers, staging, suballocation or upload
byte-budget policy.

## Combined atlas and sampling

`create_atlas.py` now also embeds one deterministic combined sheet while
retaining every individual tile PNG for HUD icons and reference draws. The
sheet has 16 columns of 64-pixel source tiles, a four-pixel replicated gutter
on each side, 72×72 cells and a 1152×144 extent for 25 tiles. `atlas_png()`
loads the embedded bytes; no runtime file or external texture service is
required.

`MeshMaterial::voxel_atlas` supplies columns, mip-zero tile pixels and gutter
to packed draws. Recorded commands snapshot it. `surface` bits 16–23/24–31
carry columns/tile pixels; `flags` bits 8–15 carry gutter. Zero/default
metadata preserves standalone-texture behavior. `voxel.vert` forwards the tile
as a flat integer. `mesh.frag` remains one source, with generic and
`WS_VOXEL_ATLAS` fragment variants in chunked and bindless descriptor tiers;
the pinned compiler emits eight mesh-stage arrays and no compiler runs during
normal builds.

The voxel fragment derives LOD from continuous, unwrapped UVs scaled into
atlas dimensions, clamps it to `floor(log2(gutter))` (level 2 for the game's
four-pixel gutter), then uses explicit-LOD sampling at the wrapped tile cell.
This preserves the source art's logical 16×16 resolution without a `fract`
seam derivative spike or neighboring-cell bleed at high mips. Generic
standalone reference draws can opt into only the same LOD ceiling; ordinary
generic meshes retain automatic LOD.

An initial real-world atlas/reference comparison reported 62,020 differing
bytes with maximum channel delta 195. The cause was not face generation or tile
selection: the atlas correctly capped LOD for its gutter while the standalone
reference used unrestricted automatic LOD. Matching the reference's LOD ceiling
reduced the result to 42 differing bytes with maximum channel delta 1. The
remaining difference is normalized atlas-address rounding. The real-world and
mixed-tile comparisons explicitly bound that channel delta; they do not adopt
a general visual-similarity threshold. Dedicated repeated-UV untextured cube
comparisons remain byte-exact.

## Pass ordering and draw counter

The renderer performs one section visibility run, then opaque in storage
order, cutout and finally liquid. Opaque writes depth. Cutout and liquid
depth-test without writing depth; only opaque terrain casts shadows because
the shadow pass has no alpha test. `order_back_to_front` is the real shared
helper used by the app and tests. It sorts far-to-near and then by signed
section X/Y/Z, mesh ID and original source index, using `std::stable_sort`.
This provides deterministic total tie-breaking rather than depending on worker
completion order.

The generic reference has no per-vertex tile, so only the test harness splits
it into maximal same-tile quad runs. Those runs preserve the packed class
mesh's exact quad order, geometry and draw order. Production packed meshes are
not split by tile.

CPU tests cover mixed-material classes, exact per-vertex tile IDs, cutout/ice
occlusion, empty classes, liquid/cutout ordering, signed coordinate ties, mesh
ID/source-index ties and idempotent ordering. GPU application-frame assertions
also require unique classes per section, at most three meshes per section and
`draw_calls <= 3 * visible_sections`, with nonzero section and draw counts.

## Focused verification

```powershell
. .\tools\dev-shell.ps1
cmake --build --preset debug --target test_voxel_logic test_voxel_frame_gpu test_ui_mesh
build/debug/bin/test_voxel_logic.exe
build/debug/bin/test_voxel_frame_gpu.exe
$env:WS_VOXEL_GPU_FORCE_CHUNKED = '1'
build/debug/bin/test_voxel_frame_gpu.exe
ctest --preset debug -R "voxel|ui_mesh" --output-on-failure
```

Results on the reference AMD device:

- Direct CPU suite: **78/78 cases and 581,408/581,408 assertions passed**.
- Direct default bindless GPU suite: **4/4 cases and 1,204/1,204 assertions
  passed**, zero skipped.
- Direct forced chunked GPU suite: **4/4 cases and 1,208/1,208 assertions
  passed**, zero skipped. Its log confirms `chunked tables (bindless was not
  requested)` and the test requires the actual non-bindless tier.
- Repeated-UV cubes: zero differing bytes at repeats 1, 2, 16, 64 and 255.
- One mixed-tile atlas mesh versus six standalone-tile draws: zero differing
  bytes at repeats 1, 2 and 16 in both tiers.
- Real-world atlas/reference comparison: 42 differing bytes, maximum channel
  delta 1. Application-frame sky ratio 0.40013, north/east horizon rows 93/86
  of 240, bottom-center pixel `45,82,141`, and ten-degree-turn displacement
  -36 pixels.
- Broad focused CTest selection: **327/327 passed**, zero failed, in 1,163.00
  seconds. This intentionally broad expression also selected terrain and
  physics cases; no narrower result is substituted for it.

The 320×240 GPU harness uses legacy `World::generate`, not production
streaming. Khronos validation is unavailable on this host, so a zero validation
message count is not validation evidence. No images were inspected.

## Generated-asset checks and complete Debug gate

```powershell
& .\tools\compile_shaders.ps1 -Check -Compiler "E:\ClaudeTemp\glslang-16.6.0\bin\glslang.exe"
python scripts/create_atlas.py --check
. .\tools\dev-shell.ps1
cmake --build --preset debug
ctest --preset debug --output-on-failure
```

Pinned glslang 16.6.0 reports both generated shader headers in sync. The atlas
check reports all 25 tiles in sync. The complete Debug gate exited 0:
**2,606/2,606 tests passed, 0 failed, 0 skipped**, in **1,076.57 seconds**.
Test 1 is `check_deps`; the complete gate includes it. A first complete build
attempt encountered `LNK1104` for `voxel_chunk_layout_bench.exe`; no voxel
process remained and an immediate single-target retry linked successfully. The
subsequent complete build and test gate passed. This transient link lock is not
presented as a test failure or a source defect.

## Release performance record

The final Release `voxel_game` target built successfully. A separate
23-second-protocol smoke (eight measured seconds) at distance 128 completed
with both required markers, a settled final five seconds, **217 draws** and
**58,014 triangles**, versus the T4.2 median of 649 draws and the same triangle
count. It is a launch/protocol smoke, not one of the accepted performance
samples.

Twelve accepted captures from the final Release executable completed the
matching fixed-seed/fixed-camera protocol: three 23-second runs at each of
128/256/512 and three 83-second runs at 512. Standard 128/256 and extended 512
settled their final five seconds; standard 512 remained a streaming transient.
The complete per-run values, p50/p95/p99 table, ranges, upload accounting,
memory and reproduction commands are in `benchmark-results/voxel-t43/README.md`
and its two JSON summaries. No performance-heavy build or test ran concurrently
with a capture.

| Distance / capture | Draws T4.2 -> T4.3 | Update p95 T4.2 -> T4.3 | Wall p95 | GPU p95 | Peak private T4.3 |
|---|---:|---:|---:|---:|---:|
| 128 / 23 s, settled | 649 -> 217 (-66.56%) | 1.664 -> 1.831 ms (+10.04%) | 3.882 -> 4.510 ms (+16.18%) | 2.547 -> 3.894 ms (+52.89%) | 229.438 MiB |
| 256 / 23 s, settled | 2,218 -> 744 (-66.46%) | 3.008 -> 6.681 ms (+122.11%) | 4.753 -> 8.232 ms (+73.20%) | 3.387 -> 4.648 ms (+37.23%) | 307.465 MiB |
| 512 / 23 s, transient | 6,859 -> 2,740 (-60.05%) | 14.399 -> 13.224 ms (-8.16%) | 18.951 -> 15.326 ms (-19.13%) | 5.936 -> 6.777 ms (+14.17%) | 637.211 MiB |
| 512 / 83 s, settled | 7,988 -> 2,740 (-65.70%) | 14.007 -> 12.322 ms (-12.03%) | 19.138 -> 14.476 ms (-24.36%) | 6.954 -> 6.972 ms (+0.26%) | 711.180 MiB |

Settled 512 reaches 2.07 draws per visible section, and mesh records fall from
25,823 to 8,792. Tail mean update falls 12.94% and draw submission falls
37.52%, from 3.409 to 2.130 ms/frame. Settled measured-window CPU upload time
falls 57.57%, median startup upload time 25.35% with unchanged startup bytes,
peak working set 3.32% and peak private bytes 1.14%. Packed payload size is
unchanged: its same-topology 52.63% saving remains the T4.2 benefit, not a new
T4.3 vertex reduction. Settled actual upload bytes are 69,839,928 -> 69,177,672;
the generic equivalent of T4.3's topology is 146,041,752 bytes.

The >5% regressions are explicitly retained. Standard 128/256 update, wall and
GPU p95 all regressed. The small/medium GPU p95 ranges are tight and entirely
above their T4.2 ranges, so they are not dismissed as run noise. The atlas adds
cell selection, continuous-UV LOD query and explicit-LOD sampling; the measured
pattern is consistent with added fragment cost being offset by batching at
settled 512, but whole-command-buffer timestamps cannot prove per-stage
causation. At 256, update p50 improves, tail draw submission falls 20.56%, and
the final five seconds contain no mesh/upload work, so the p95 regression is
not explained by tail meshing, upload conversion or draw-loop iteration. Its
remaining source is unresolved on this reference host.

Standard 512 is not like-for-like: T4.3 integrated 20.18% more mesh jobs and
reached 16.48% more final triangles plus 171 more visible sections in the same
23 seconds. Its GPU increase and memory rise are therefore recorded as
transient workload observations. The matching settled-512 GPU p50/p95/p99
changes only +0.96%/+0.26%/+0.20%, while update/wall improve. This favorable
long-distance result does not erase the small-scene regressions.

The first extended sequence's run 0 stopped during renderer initialization
after `renderer2d_.init()` began, without percentile or done markers; the
wrapper rejected it and no cause was established. The incomplete attempt is
retained under `build/release/voxel-t43-settled-512-final/`, not summarized as
a sample. A fresh three-run `...-final-v2` sequence completed successfully,
settled and emitted both required markers. All twelve accepted captures have
no stderr error lines. PowerShell 5.1 returned no redirected-process exit code,
so complete output markers remained the acceptance condition.

T4.3 meets its structural target and improves settled long-distance CPU/wall
costs, but it is not an unconditional performance win on this host. No declared
60 FPS, p95/p99 or hitch acceptance is inferred.

## Open evidence and scope boundary

The declared 1080p/60 FPS, 2020-or-newer 6 GB GTX 1660 / RX 5600-class target,
its p95 <=16.7 ms / p99 <=25 ms / no >50 ms hitch gate, packed-shadow
correctness on the old AMD driver, production-streamer/native gameplay
acceptance, moving/edit and per-pass GPU attribution, dedicated VRAM, long-soak
and device-matrix evidence remain open. Process private bytes are not dedicated
VRAM. No store, telemetry, relay or external legal action was attempted.
