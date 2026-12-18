# Voxel Engine Roadmap

Use Luanti as an architectural reference, not as a codebase to copy. The goal
is a compact, data-oriented voxel engine optimized for cache locality, bounded
memory, low frame-time variance and static dispatch.

## Design rules

- Compact block IDs in contiguous chunk storage; direct indexing in hot loops.
- No per-voxel allocations, pointer-heavy block objects or virtual block calls.
- World data and CPU meshing do not own GPU handles or graphics lifetime.
- Keep content definitions separate from generic algorithms.
- Background queues are bounded, coalesced and revision-aware.
- Generation remains deterministic regardless of chunk/job order.
- Measure before changing chunk layout, draw/material grouping or compression.

## Target ownership boundaries

| Module | Responsibility |
|---|---|
| `ws::world` | Chunk storage, coordinates, revisions, dirty state and the generic load/evict lifecycle; mesh data stays renderer-independent in the app |
| `ws::world::generation` (future) | Deterministic terrain, biome, cave, ore and decoration passes |
| `voxel` application | Block/item IDs, material definitions, rules, recipes and game content |
| `voxel::VoxelRenderer` | GPU chunk meshes, uploads, draw ordering and GPU lifetime |
| `ws::physics3d` | Voxel collision and character movement |
| `ws::gameplay` | Inventory, crafting and tool capability evaluation |
| `ws::audio` | Audio DSP and playback |

The generic storage lives in `ws::world`: the app uses its sparse
`ChunkDirectory`; the old fixed `ChunkedGrid3D` remains only beside the
one-release `ws::gameplay` alias pending that compatibility removal.

## Milestones

### 0 — correctness and measurement

- [x] Preserve deterministic world-generation and controller tests.
- [x] Keep `WS_VOXEL_BENCH` as the repeatable CPU benchmark.
- [x] Measure world generation, CPU meshing and CPU upload staging/submission separately; report payload bytes and generated vertex/index counts.
- [x] Report rolling frame-time p50/p95/p99 and per-benchmark-phase percentiles.
- [x] Add per-frame-slot Vulkan timestamp queries around the submitted shadow + main render passes; collect only after the slot fence, without stalling or including presentation/vsync.
- [x] Add a fixed-camera scalability benchmark with a warm-up interval, configurable render distance/window extent/VSync, per-second scene counters, and update-CPU, wall-frame and GPU p50/p95/p99.
- [x] Keep benchmark update cost separate from the wall interval between update starts so presentation/pacing does not get mislabeled as game CPU work.
- [x] Add benchmark-only shadow modes to distinguish the receiver's 3×3 PCF filtering cost from the depth-only shadow-map pass.

**Scalability benchmark protocol**

Set `WS_VOXEL_BENCH_MODE=scale`, `WS_VOXEL_BENCH=23` (3 seconds warm-up + 20 seconds measured), `WS_VOXEL_BENCH_DISTANCE`, `WS_VOXEL_BENCH_WIDTH`, `WS_VOXEL_BENCH_HEIGHT`, and `WS_VOXEL_BENCH_VSYNC=0`. The fixed mode does not move the player or edit blocks. Keep the seed and camera pose unchanged while sweeping one variable at a time. Capture the emitted `bench:config` line, one-second CSV rows and final percentiles for each run.

Directional shadows are opt-in in `Light3D` and remain disabled for the normal voxel-game scene. The benchmark explicitly opts in only when a shadow mode is requested, so `off` reproduces the pre-experiment baseline.

To isolate shadow cost, repeat one identical fixed-scene configuration with `WS_VOXEL_BENCH_SHADOW_MODE=full`, `no-receive`, and `off`. `no-receive` still renders the depth-only shadow map but disables receiver PCF lookups; `off` disables both. The full-to-no-receive GPU-time delta estimates PCF cost, while no-receive-to-off estimates shadow-map rendering cost. Unsupported queues report GPU timing unavailable.

### 1 — CPU meshing and renderer ownership

- [x] Remove GPU handles and upload/destroy calls from `World`.
- [x] Introduce renderer-independent CPU mesh data.
- [x] Move GPU chunk ownership to `VoxelRenderer`.
- [x] Replace per-face `vector<bool>` allocations with fixed scratch arrays
  (maximum plane = 16×64 = 1024 cells).
- [x] Read interior cells through one chunk span; use global lookup only for
  the one-cell boundary halo.
- [x] Add a headless CPU mesh validity test.
- [x] Verify CPU/GPU suites on CI and target PC. (CPU suites run in CI since the T0.2 ci.yml change; the opt-in GPU frame harness stays Windows/GPU-hardware-local - no CI GPU - and was smoke-verified headless on llvmpipe during the T0.3 baseline capture.)
- [x] Compare meshing time and edit-time frame spikes against baseline. (Baseline captured 2026-12-06 under benchmark-results/voxel-baseline/: scale runs at distances 64/128/256 plus the spin/still/move/edit phase run; later perf tasks compare against it.)
- [x] Reuse CPU mesh output capacity across rebuilds, including async result handoff through buffer swaps.
- [x] Classify all exposed faces and tile IDs in one chunk traversal, then
  build greedy masks by tile without rereading voxel neighbors.
- [x] Cache chunk bounds/frustum visibility once per chunk per frame.
- [x] Keep tile-indexed CPU mesh vectors in the renderer and clear them
  without releasing capacity between rebuilds.
- [x] Replace the per-rebuild heap face cache with a fixed-size cache.
- [x] Reuse renderer upload-staging vectors and count renderer vector-capacity growths. The renderer API still copies into its own CPU/GPU mesh storage; those internal allocations are not included in this counter.
- [x] Verify CPU/GPU suites on CI and target PC. (CPU suites run in CI since the T0.2 ci.yml change; the opt-in GPU frame harness stays Windows/GPU-hardware-local - no CI GPU - and was smoke-verified headless on llvmpipe during the T0.3 baseline capture.)

**Exit:** same world geometry, CPU meshing without an active renderer, and no
regression in edit-time p95 frame time.

### 2 — bounded asynchronous meshing

- [x] Fixed-capacity dirty-chunk queue with duplicate coalescing.
- [x] Monotonically increasing per-chunk revisions.
- [x] Immutable chunk-plus-halo snapshots before worker dispatch.
- [x] Worker thread meshes snapshots only; no renderer/GPU access.
- [x] Discard results whose source revision is stale.
- [x] Render-thread upload with bounded carry, a measured byte budget and an
  independent completed-result cap (T4.4 supersedes the original two-result
  limiter).
- [x] Prioritize queued chunks by current player X/Z distance at worker dequeue time; initial generation remains synchronous.
- [x] Join worker before releasing snapshots during shutdown.
- [x] Extract the bounded worker queue into a CPU-only AsyncChunkMesher;
  the renderer now only consumes completed CPU results and owns GPU uploads.
- [x] Cover rapid same-chunk edits, newest-revision publication, coalescing,
  result invalidation and worker shutdown in the normal headless logic suite.

**Exit:** gameplay edits never synchronously mesh/upload; stale jobs cannot
overwrite current geometry; queue memory is bounded.

### 3 — block definitions and tool capabilities

- [x] Compact `BlockDef` and `ToolDef` tables indexed by IDs.
- [x] Encode solidity, render class, occlusion, collision, mining group/level,
  hardness, drop, sound and emitted light.
- [x] Pure `get_dig_result(block, tool, wear)` calculation.
- [x] Held-button mining progress; cancel when target changes.
- [x] Crack-stage overlay, mining levels and material-specific speeds.
- [x] Exact durability/wear behavior and hand-mining fallback.
- [x] Tests for tool selection, level requirements, hardness, wear edge cases.

No per-block heap objects, virtual dispatch, string comparisons or registry
lookups in the mining loop.

**Landed:** `be50c2c14` (ws::gameplay dig/wear rules), `131fe5c83` (app
block/tool tables + tool-aware crafting), Phase C (held-LMB mining loop,
crack overlay, durability bars, mining progress HUD, tool recipes).

Content: 24 block rows, 10 tool capabilities (hand + 3 tiers x 3 groups),
15 shapeless recipes. Tool tiers: wood/stone/iron (speed 2/4/6, level 1/2/3,
wear 60/132/251). Stone/ores need a pickaxe; iron_ore needs stone tier+.
Dirt/grass/wood/planks are hand-harvestable but faster with the right tool.

### 4 — staged procedural generation

- [x] Split generation into terrain/climate, biome surface, cave, ore,
  decoration and fluid-fill passes. One validated sampled-column cache is
  reused by every pass; generation can stop after any pass for headless tests.
- [x] Keep parameters/content rules separate from pass algorithms.
  `production_content.hpp` holds the compiled tables Phase 7 will replace with
  validated source-data compilation.
- [x] Biomes use climate and optional altitude/vertical blending. The typed
  WorldSampler remains authoritative for those fields; game passes map its
  surface material instead of creating a competing climate model.
- [x] Ore rules encode host blocks, depth, scarcity, shape and seeded offsets.
- [x] Decoration rules encode place-on, support footprints, density and biome
  masks. Sites are region-seeded and sorted globally by z/x/rule; primary
  support/trunks/floors precede secondary crowns/walls/roofs.
- [x] Structures can cross chunk boundaries without seams. The seven-cell halo
  is derived as feature radius + support radius, and each chunk clips feature
  writes to its own cells; forward/reverse generation and all four borders and
  corners are covered headlessly.
- [x] Reuse column climate/height fields instead of sampling repeatedly.
  (The sampled halo is validated and collapsed once into per-column surface,
  water, biome and feature fields; all six passes and feature support read it.)
- [x] Verify chunk-order-independent generation.
  (T2.7 compares a signed 5×5 area across 20 seeded request orders at each of
  1, 2, 4 and default workers, plus cold/pre-warmed and copied samplers,
  cancellation/retry and actual World eviction/reload. All 1,083,839 focused
  assertions passed; no unordered completion iteration affects generated bytes.)

### 5 — chunk lifecycle and streaming

- [x] Move generic chunk storage from `ws::gameplay` to `ws::world`.
- [x] Separate world/chunk coordinates from fixed world dimensions.
- [x] Sparse directory of loaded chunks; dense contiguous storage per chunk.
  (`ws::world::ChunkDirectory<Chunk>`; a read never materializes a chunk,
  a write refuses an unloaded one, the seed region is a loader choice and
  not an extent, and negative world coordinates resolve to negative
  chunks. The removed `kWorldSizeX/Z`, `kChunkCount` and `chunk_slot()` are
  not coming back.)
- [x] Explicit states: absent, requested, generating, resident, dirty,
  meshing, ready-to-upload, saving and evictable (`ws::world` owns the exact
  transition table; the app owns generation/mesh/eviction policy).
- [x] Generate and mesh on one `ws::jobs` pool, prioritized by player distance,
  with cooperative cancellation outside the keep band and bounded per-frame
  generation, Result integration, mesh admission/upload and unload work.
- [x] Add vertical chunking only when world-height/streaming requirements justify it.
  (D5 is 128-high columns with two independently addressed 16×64×16 meshing
  sections. Loading/eviction remain horizontal-column operations; jobs, culling,
  GPU meshes and cross-section edits use section identity.)
- [x] Benchmark 16³, 16×32×16 and current 16×64×16 layouts.
  (T2.5 also measured 16×128×16: four rotated Release rounds over one production
  seed, camera and 524,288-cell source. The selected layout balances draw count
  and worst-section mesh latency; see ARCHITECTURE.md for the complete table.)
- [x] Bound generation and unload work per frame.
- [x] Generate normal Play directly from typed `WorldSampler` regions, with
  one shared, lazily initialized hydrology cache per sampler/plan. No PNG is
  generated, written, read or reconstructed in continuous production
  streaming; PNG is an explicit preview/import product only.
- [x] Make the current production boundary explicit: a 4096×4096 plan at
  routing scale 8, mapped to signed game X/Z `[-2048,2047]`. Out-of-plan
  requests are refused before job submission and terminal out-of-plan Results
  are discarded once. Larger hydrological worlds still require cached
  regional flow graphs, not an "unlimited world" claim.
- [x] Select a deterministic safe spawn from final generated content without
  requiring resident chunks, then hold entry for the plan-clipped 3×3
  collision neighborhood with real residency/queue progress.
- [x] Keep unloaded and finite-plan-edge cells collision-solid for movement
  while leaving them non-targetable to interaction rays; cover signed travel,
  all four corners, clipped entry neighborhoods and cancellation headlessly.
- [ ] Accept a continuously moving ten-minute walk with bounded memory, no
  load stalls and target-GPU frame times. The completed 120-second Radeon
  regression stopped at a terrain wall after 43.195 blocks, recorded 18 wall
  frames over 50 ms and then measured a stationary queue/memory plateau. It
  is useful regression evidence, not this acceptance gate.

Do not blindly copy Luanti's 16³ MapBlock. T2.5 measured it: for the same
128-high source, 16³ has the smallest individual mesh job but 121 total draws
versus 79 for both selected 16×64×16 sections and monolithic 16×128×16. The
selected sections avoid a whole-column remesh after an upper edit and reduce
median worst-section meshing from 8.472 ms (128-high) to 5.270 ms. Production
terrain is not being raised: its existing maximum height is 56, and the added
Y space is headroom for later construction and content.

### 6 — persistence

- [x] Versioned VXCH v1 header with signed coordinates, generator/content
  versions, exact palette/payload lengths, dimensions and CRC-32 checksums.
- [x] Serialize compact block IDs and column metadata with deterministic
  first-appearance palettes and LSB-first bit-packed indices.
- [x] Select RLE only where its complete payload is strictly smaller than the
  palette candidate; golden vectors pin both choices and exact bytes.
- [x] Save through a temporary file and atomic replace (T3.2): sparse VXRG v1
  regions hold 32x32 chunks behind a checksummed directory. Saves validate the
  old records, retain untouched VXCH bytes and use the settings FileSystem's
  atomic replacement; failures leave the previous valid region intact.
- [x] Saved-first acquisition and edited-only revision tracking (T3.3): normal
  Play reads compatible saved chunks on streamer workers and generates only on
  a genuine miss. Every real edit advances an app-owned revision; successful
  saves acknowledge exactly their snapshot, never a newer edit.
- [x] Bounded asynchronous disk I/O, five-second autosave, nonblocking pause
  drain and blocking orderly-exit flush (T3.4). A dedicated one-thread
  `ws::jobs::JobSystem` owns all region/session/recovery I/O; the owner takes
  at most eight immutable chunk snapshots per batch and integrates at most two
  completions per normal update. Exact revision acknowledgement, lifecycle
  restoration, retry/backpressure and content -> region/session -> recovery
  cleanup ordering are covered by fake-filesystem failure tests.
  `SavedChunkSource::save_chunk` remains the synchronous focused-test primitive;
  the worker uses its const `save_snapshot` counterpart.
- [x] Recover from truncated, corrupt or unknown-version chunks in live saves
  (T3.5). Production quarantines the damaged region through a fresh atomic
  `.corrupt[.n]` rename, regenerates on the disk worker's durable-commit path,
  preserves independently healthy sibling records and returns only a reloaded
  owned chunk for adoption. Sources without a recovery handler still reject
  damage; I/O failures are never healed.
- [x] Save complete player/world session state (T3.6): exact
  position/velocity/yaw/pitch, 27 inventory slots with tool wear, selected
  hotbar slot, game time, settings overrides, world name/creation timestamp and
  seed/generator/content identity. Versioned `ws::settings::json` migrates v1
  explicitly, retains unknown fields, rejects unsupported/newer/incompatible
  documents without overwrite and uses safe spawn for unsafe saved poses.
- [x] Manage worlds through a stable-ID manifest (T3.7): the title screen
  creates/lists/loads/renames/deletes worlds and imports the old seed-derived
  location without moving it. One catalog worker serializes metadata writes and
  native confirmation; the later disk worker records prospective region/session/
  recovery destinations before data writes. Delete removes only recorded files,
  preserves unrelated/unrecorded files and keeps a failed/stale entry retryable.
- [x] Never serialize GPU meshes, rebuildable lighting or owner-thread state.

The stable VXCH/VXRG wire contract is `libs/world/FORMAT.md`; its
block/biome-aware implementation remains app-owned in
`src/persistence/chunk_codec.*`, `src/persistence/region_store.*`,
`src/persistence/saved_chunk_source.*` and `src/persistence/chunk_saver.*`.
Normal Play reads existing regions from the selected manifest entry's stable
path (or non-moving legacy seed-derived import) before generating and schedules
bounded asynchronous saves. Generator/content versions
must match 2/1. No-handler sources reject incompatible data without overwrite;
production's explicit recovery path quarantines and regenerates it rather than
migrating implicitly. Focused fake-filesystem tests cover saved hits/misses,
revision-safe writes, owner edits during I/O, stale completions, independent
budgets, cancellation, pause/exit, every recovery commit/cleanup failure and
bounded truncation/bit-flip/malformed-directory sweeps. T3.6's v2 session
round-trips every live gameplay field, including bitwise-exact controller pose
and per-slot wear, and its edit/quit/relaunch test reconstructs both chunks and
session through a fresh service. T3.7 adds stable-ID catalog/browser tests,
legacy import, native-dialog cancellation/refusal, menu hit-testing, managed
save-path/inventory ordering and quarantine recording. Health/survival state is
a later task; native world-management/production-process relaunch,
interrupted-save, recovery-HUD and one-hour acceptance gates remain open.

### 7 — lighting and fluids

- [ ] Compact sunlight and local-light values per cell.
- [ ] Propagate light through active-cell queues, not world scans each frame.
- [ ] Update only regions affected by block/light-source edits.
- [ ] Deterministic gravity/lateral fluid spread with source/flowing states.
- [ ] Bound work per tick and carry unfinished work across frames.
- [ ] Test propagation and source removal across chunk borders.

### 8 — world interactions and content

- [ ] Sparse metadata for interactive blocks, not objects per voxel.
- [ ] Containers, furnaces/workstations and dropped items.
- [ ] Validated palette-based structure/schematic placement.
- [ ] Content registration only if modding is actually required; retain static
  dispatch in hot simulation paths.

### 9 — localization and UI presentation (T8.5)

- [x] Generate the app-private UTF-8 string table from English and PT-BR XML
  resources, with English fallback and validated positional printf placeholders.
- [x] Localize HUD, entry/pause/settings/inventory/crafting, world-management,
  loader/session statuses and item names without composing translated clauses.
- [x] Use bounded paint-buffer formatting that cannot end in a partial UTF-8
  codepoint; keep occasional status/dialog formatting in owned strings.
- [x] Persist the selected language in session JSON and apply changes immediately.
- [x] Capture locale at world-browser submission, including localized failure
  presentation, so worker results are stable across an owner-thread switch.
- [x] Reuse r2d's font-face stack and lazy glyph baking for every shipped string;
  accented headings fall back from the decorative ASCII pixel font to real glyphs.
- [x] Bound localized panel labels/footers with UTF-8-aware ellipsizing and cover
  settings geometry, footer fitting, font coverage and persistence headlessly.
- [ ] Perform native visual review of English/PT-BR, immediate language switching,
  accented rasterization and the Slate & Moss UI on the target platform.

T8.5 also integrates the requested `voxel-gui-visual-pass.patch`: the Slate &
Moss palette, text/panel/slot treatments, pixel-art item/tool icons and revised
HUD/menu presentation remain, while localized text and F3 diagnostics behavior
stay authoritative. F1/F2/F4–F12 address the first 11 recipes; later recipes
are click-only. No image inspection or native visual acceptance is claimed.

### 10 — accessibility (T8.6)

- [x] Scale 2D UI and pointer hit-testing through one clamped 75–200% logical
  view while leaving the 3D world in physical framebuffer coordinates.
- [x] Add standard/colorblind-safe UI, target and crack palettes, retaining
  outlines, shapes, labels, durability and mining progress as non-color cues.
- [x] Mirror break/place sound events into a bounded three-row, four-second
  localized caption queue with listener-relative direction and distance.
- [x] Freeze decorative crack-stage motion without changing mining time or its
  functional progress display.
- [x] Add press-edge toggle mining/sprint with modal reset, plus keyboard focus,
  adjustment, activation and bounded scrolling for every settings control.
- [x] Persist all accessibility settings as optional, strictly typed fields and
  verify old-save defaults, malformed-value rejection and unknown-field retention.
- [x] Cover scale/pointer geometry, compact settings chrome, contrast, captions,
  toggles and keyboard behavior with headless tests.
- [ ] Perform native high-scale layout/readability, caption/audible-output,
  screen-reader and user acceptance. Gamepad support/rebinding remains T8.2;
  fixed-size panels can exceed very small logical frames at large scales.

A separate selective visual-patch follow-up adds mesher-atlas isometric block
icons, outlined counts and hotbar labels, held-item/crafting readouts, default
slider ticks, and decorative title/menu/HUD polish. Reduced motion freezes all
imported decorative animation and fades while preserving functional mining
feedback, the persistent held-item label and existing localization/accessibility
behavior. Native visual and animation-comfort acceptance remains open. This
follow-up does not complete T8.7's streamed menu world, real loading progress,
transitions, contextual tooltips or inventory stack drag/drop.

### 11 — measured voxel rendering profile (T4.1)

- [x] Capture three fixed-seed/fixed-camera Release runs at distances 128, 256
  and 512, with draw/geometry/upload counters, owner/worker CPU timings,
  whole-command-buffer Vulkan timestamps and external process-memory samples.
- [x] Detect an unfinished streamed scene rather than treating the fixed camera
  as a steady-state guarantee. Standard 512 captures still integrated two mesh
  results per frame; extended 83-second captures settled after measured second
  59 and supply the steady long-distance reference.
- [x] Record the top three costs before pipeline work: owner-thread update,
  tile-mesh/draw fragmentation and streaming mesh/upload volume.
- [ ] Execute the frame-time/hitch gate on the declared 1080p/60 FPS,
  2020-or-newer 6 GB GTX 1660 / RX 5600-class target. The captured Radeon R7
  200/i3-9100F host is regression evidence only.

The derived records and protocol are `benchmark-results/voxel-t41/README.md`
and the two JSON summaries beside it. Settled 512 has 7,988 visible draws,
682,388 triangles, update/wall/GPU p95 of 13.583/18.721/6.587 ms and 870.117
MiB peak private process memory on that reference host. GPU timestamps are not
per-pass measurements. Later rendering tasks must compare against the matching
23-second or settled capture and retain the measured same-build noise band.

### 12 — packed voxel vertices (T4.2)

- [x] Add a public ws-only 12-byte `VoxelVertex`, 32-bit `VoxelMeshData`
  indices, typed generation-counted handles and create/destroy/draw APIs to
  `ws::ui::r3d`, while retaining the generic 32-byte `Vertex3D` API unchanged.
- [x] Keep explicit generic/voxel identity in registry entries and commands;
  validate face/AO/index data, preserve bounds and atomic replacement, and
  select packed/generic main, no-depth-write and shadow pipelines per command.
- [x] Convert owner-thread section meshes against one shared minimum render-space
  corner (`local = input-minimum`), preserve UV repeats and winding, and restore
  positions with the same origin at draw time; generate committed main/shadow
  voxel SPIR-V without a build-time compiler.
- [x] Cover byte layout, invalid data, stale/wrong-family handles, mixed-family
  commands, exact real-mesher conversion and shader freshness headlessly.
- [x] Execute real Vulkan readback on the reference host: packed/generic cubes
  with UV repeats 1/2/16/64/255 and actual culled/ordered world geometry are
  byte-identical; the application frame's horizon and turn-direction assertions
  pass. This is not packed-shadow, production-streamer or target-GPU acceptance.
- [x] Exercise startup and the matching standard/extended Release protocol on
  the reference host. Twelve accepted captures from one corrected build show
  settled-512 uploads of 69,839,928 bytes versus 147,439,848 generic-equivalent
  bytes (52.63% saved) and 719.391 versus 870.117 MiB peak private memory.
  Update/wall/GPU p95 is 14.007/19.138/6.954 ms versus T4.1's
  13.583/18.721/6.587 ms. The 5.57% GPU p95 regression is outside its tight
  same-build noise band and is retained as a reference-host cost; the
  still-streaming standard 512 update/wall p95 regression is 6.84%. Raw runs,
  all percentiles, CPU-conversion costs and anomalies are in
  `benchmark-results/voxel-t42/`.
- [ ] Execute the declared-target frame-time/hitch gate. AO/light shading,
  render-class batching, device-local/suballocated buffers and later Phase 4
  work remain separate tasks.

### 13 — render-class meshes and atlas sampling (T4.3)

- [x] Replace per-tile section ownership with exactly three class-indexed mesher
  outputs (opaque/cutout/liquid), retain only nonempty GPU classes, and keep the
  exact tile on every CPU and packed vertex. Greedy merge keys include both
  class and tile; all class replacements succeed before old geometry retires.
- [x] Generate one embedded 16-column atlas with four-pixel replicated gutters
  and carry its layout through material commands/push constants. Voxel shaders
  select the flat per-vertex tile in both descriptor tiers, derive LOD from
  continuous UVs, cap it from the gutter and sample the selected cell explicitly.
- [x] Keep opaque depth writes and shadow casting; draw cutout then liquid with
  depth testing but no depth writes, ordered far-to-near with stable section,
  mesh-ID and source-index tie-breakers. Generic standalone reference draws can
  opt into the same LOD cap without changing ordinary generic texture behavior.
- [x] Cover exact tiles, mixed materials, empty classes, cutout occlusion and
  total liquid/cutout ordering headlessly. Real Vulkan readback passes in both
  bindless and genuinely forced chunked tiers; mixed-tile draws are byte-exact,
  real-world atlas/reference rounding is bounded to one channel LSB, and the
  application-frame counter enforces at most three draws per visible section.
- [x] Repeat the standard/extended Release protocol. Settled-512 draws fall
  7,988 -> 2,740 (-65.70%), update/wall p95 improves 12.03%/24.36%, GPU p95
  changes +0.26%, and peak private process memory falls 1.14%. Settled 128/256
  GPU p95 instead regresses 52.89%/37.23%; their update/wall regressions and
  transient-512 GPU regression are retained and analyzed rather than hidden.
- [ ] Isolate the reference-host update-tail regressions and execute
  declared-target frame/hitch acceptance. The atlas's added fragment work is
  consistent with the measured small-scene GPU cost, but whole-command-buffer
  timestamps do not prove per-stage causation. T4.4's captures below supersede
  the buffer/upload policy, not this unresolved attribution work.

The twelve accepted captures, all percentiles/ranges, upload accounting and the
failed-then-repeated extended launch are recorded in
`benchmark-results/voxel-t43/` and
`AGENT_TASKS/reports/2026-12-15-voxel-t43-render-classes/REPORT.md`.

### 14 — device-local mesh arenas and byte-budgeted uploads (T4.4)

- [x] Add explicit host-write/device-local `ws::gfx` buffer profiles and a
  Vulkan-free VMA-backed `BufferArena` with stable allocation IDs, shared
  buffer/offset handles, deterministic first-fit/coalescing, reusable fenced
  staging and overflow-checked fresh-block compaction plans.
- [x] Upload generic and packed meshes into large device-local blocks; bind
  explicit vertex/index offsets in main and shadow paths. Retire suballocations
  after frames in flight, compact only after due releases, update live bindings
  and retire old whole buffers separately. Idle frames perform no uploads or
  all-block compaction scans.
- [x] Replace the two-result upload limiter with 1 MiB/update, 4 MiB bounded
  carry and eight results/update; one oversized first result makes progress.
  Cache terminal results in existing address-keyed mesher entries until
  admitted. Stale results consume an integration slot but no upload bytes.
- [x] Preserve all-class atomic replacement. A deterministic second-class
  upload failure leaves the old section handles/order intact; a later complete
  retry retires the old handles only at commit. Growth, nonzero offsets,
  compaction, retirement and idle behavior run on the real GPU in both tiers.
- [x] Repeat the standard/extended Release protocol. Settled 512 retains 2,740
  draws and 1,323 visible sections, with GPU p95 +0.26%, but update/wall p95
  regresses 42.20%/34.68%; settled 128 update/wall p95 regresses
  48.28%/21.75%, while 256 improves 19.97%/6.09% with wide run ranges. Standard
  512 remains a different streaming transient. Startup upload cost and process
  memory changes are retained in the complete comparison.
- [ ] Profile and isolate the new owner-thread/upload p95 costs (including
  per-mesh copy submissions and automatic compaction), then execute the
  declared-target frame/hitch gate. Existing counters and whole-command-buffer
  timestamps do not establish their cause; no performance acceptance is
  inferred from structural completion.

The twelve accepted captures, exact per-run values/ranges and all regressions
are in `benchmark-results/voxel-t44/` and
`AGENT_TASKS/reports/2026-12-16-voxel-t44-device-local-uploads/REPORT.md`.

### 15 — four-corner AO and smooth-light mesh keys (T4.5)

- [x] Compute four-corner AO from each visible face's exterior side/diagonal
  probes using `BlockDef::occludes`; the existing one-cell halo covers section
  corners and vertical boundaries. Preserve CPU AO/reserved-light bytes through
  the unchanged 12-byte packed vertex format.
- [x] Include complete AO/light signatures in greedy compatibility. Nonuniform
  source faces remain 1×1; equal uniform signatures merge, flat AO3/light0
  planes retain exact old positions/UVs, and different gradients never merge.
- [x] Expand edit invalidation to a deterministic, deduplicated 27-cell
  neighborhood of resident sections, covering diagonal chunks and adjacent
  vertical sections without changing world storage or loading policy.
- [x] Interpolate AO only in packed terrain shaders through the existing
  location-0 normal varying's `w` component and attenuate albedo light by
  `0.45 + 0.55 * AO/3`, leaving highlights separate, generic meshes unchanged
  and reserved light inert. Regenerate committed SPIR-V with pinned glslang.
- [x] Cover known occlusion, border halos, flat/golden merging, reserved-light
  keys and resident edit dependencies headlessly. Real Vulkan readback checks
  numeric AO0–AO3 attenuation and light inertness in both descriptor tiers;
  AO-aware packed atlas/standalone world comparison stays within one channel
  LSB, and AO3 generic/packed cubes remain byte-identical.
- [x] Repeat the standard/extended Release protocol with the final shader.
  Settled 512 retains 2,740 draws but triangles rise 105.78% and GPU p95
  36.31%; startup packed bytes/meshing rise 112.07%/24.16%, and peak private
  process memory rises 73.52%. All >5% p95 regressions, transient/memory limits
  and four rejected separate-varying device-loss captures are recorded.
- [ ] Propagate and shade real light in Phase 5; execute declared-target
  frame/hitch, native visual, packed-shadow, production-streamer, long-soak and
  device-matrix acceptance. Khronos validation is unavailable on the reference
  host, and no image inspection or external acceptance is claimed.

The twelve accepted captures, all percentiles/ranges, mesh/upload/memory costs
and the controlled shader-interface investigation are in
`benchmark-results/voxel-t45/` and
`AGENT_TASKS/reports/2026-12-17-voxel-t45-ao-light-keys/REPORT.md`.

### 16 — measured section culling (T4.6)

- [x] Retain per-section frustum culling and derive deterministic non-occluding
  component/face connectivity on mesh workers from the same immutable snapshot.
  Preserve independent entry-face paths and solid-frontier visibility.
- [x] Bound worker scratch to one section, retain frame queue/epoch scratch, and
  conservatively reopen all frustum-visible geometry for pending neighbors,
  blocked cameras and disabled mode. Skip flooding for exposed surface scenes.
- [x] Commit replacement geometry, metadata and stable mesh links together;
  preserve old complete state on failure and retire links before unload erases
  their nodes. Append occlusion policy/visit/cull counters to benchmark CSV.
- [x] Test air/solid/transparent, tunnels, visible/leaky/enclosed sections,
  alternate entries, vertical connections, fallback, epoch wrap and capacity.
  Both Vulkan tiers prove exact sealed off/on pixels and exact pending fallback.
- [x] Capture three standard terrain/sealed A/B runs per distance and three
  settled 512 runs per policy. Sealed 128/256 update/wall/GPU p95 improve
  30.67/54.90/49.62% and 66.67/62.77/60.99%; settled sealed wall/GPU p95 improve
  9.38/58.16%, but update p95 improves only 4.17% and transient update p95
  regresses 9.21%. Terrain update/wall p95 regressions reach 115.43/42.89%
  standard and 15.86/14.92% settled; all p95/p99 deltas are documented.
- [x] Reassess draw submission after stable-link culling. Settled sealed-auto
  submits one draw with 0.874 ms tail submission against 10.856 ms update, so
  no GPU-driven indirect draw API is justified by the captured costs.
- [ ] Execute declared-target frame/hitch, native visual/gameplay, moving/edit,
  per-pass, dedicated-VRAM, long-soak and device-matrix acceptance. Khronos
  validation is unavailable; two rejected extended `VkResult -4` attempts keep
  reference-driver reliability open and no root cause or external acceptance
  is claimed.

The six accepted summaries, all metrics/ranges, raw-capture locations and
reproduction commands are in `benchmark-results/voxel-t46/`; the delivery and
verification record is
`AGENT_TASKS/reports/2026-12-18-voxel-t46-measured-culling/REPORT.md`.

## Performance acceptance metrics

| Metric | Purpose |
|---|---|
| Generation ms/chunk | World creation cost |
| CPU meshing ms/chunk | Mesher throughput |
| Exposed faces vs emitted quads | Greedy merging effectiveness |
| Upload bytes/ms | Render-thread transfer pressure |
| Dirty, queued and stale chunks | Async queue health |
| Visible chunks and draw calls | Culling/submission efficiency |
| Frame time p50/p95/p99 | Smoothness and spikes |
| GPU frame time | Actual submitted graphics work; Vulkan timestamp interval, excluding CPU recording and presentation |
| Resident bytes/chunk | Memory efficiency |

Every performance change needs before/after measurements using the same seed,
camera path, viewport and build configuration. Fewer lines or generic
interfaces are not proof of higher performance.

## Luanti references

- [Biome generation](https://github.com/luanti-org/luanti/blob/master/src/mapgen/mg_biome.cpp)
- [Ore generation](https://github.com/luanti-org/luanti/blob/master/src/mapgen/mg_ore.cpp)
- [Decoration placement](https://github.com/luanti-org/luanti/blob/master/src/mapgen/mg_decoration.cpp)
- [Tool capabilities and wear](https://github.com/luanti-org/luanti/blob/master/src/tool.cpp)
- [Client mesh worker](https://github.com/luanti-org/luanti/blob/master/src/client/mesh_generator_thread.cpp)
