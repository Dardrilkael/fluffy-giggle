# Voxel Game: Production Plan (agent-executable)

Target: `apps/voxel_game` in `fluffy-giggle` (ws monorepo) -> a professional, shippable voxel game.
Written against the code as read on 2026-12-06 (`main`). Re-verify any claim before relying on it.

---

## 0. Agent operating rules (read first, apply to every task)

1. Read `CLAUDE.md` (root), `apps/CLAUDE.md`, and the `CLAUDE.md` of every lib you touch BEFORE editing.
2. **Workspace rule:** apps include only `ws/...` headers and link only `ws::` targets. No third-party header under `libs/*/include/`. If you need more of a third-party lib, grow a thin ws wrapper. `tools/check_deps.ps1` must stay green.
3. **Errors:** public APIs return `ws::core::Result<T>` / `Status`; no exceptions across lib boundaries; no allocation in audio callbacks or render loops to report errors.
4. **One commit per task** (or per phase if the task is tiny), on `main`, message `voxel: <task id> <summary>`. Do not batch unrelated work.
5. **Hot-path rules (from `VOXEL_ENGINE_ROADMAP.md`):** compact IDs, contiguous storage, no per-voxel allocation, no virtual dispatch or `std::function` in meshing/collision/simulation loops, deterministic generation independent of chunk/job order.
6. **Measure before and after** any perf change with the existing benchmark protocol (`WS_VOXEL_BENCH_MODE=scale`, `WS_VOXEL_BENCH=23`, fixed seed `0xC0FFEE`, fixed camera, `WS_VOXEL_BENCH_VSYNC=0`). Record numbers in the task report. "Fewer lines" or "more generic" is not evidence.
7. **Tests:** every task adds or extends headless tests (`test_voxel_logic`, `test_voxel_terrain_import`, `test_physics`, `test_gameplay_*`, `test_rgba_terrain_core`). GPU tests (`test_voxel_frame_gpu`) only where a GPU is genuinely required.
8. **Build/verify commands** (Linux, same as CI): `cmake --preset linux`, `cmake --build --preset linux --target voxel_game test_voxel_logic test_physics`, then run the binaries from `build/linux/bin/`. Windows: `cmake --preset debug|release` inside `tools/dev-shell.ps1`.
9. When a task finishes: tick its checkbox here AND the matching box in `apps/voxel_game/VOXEL_ENGINE_ROADMAP.md` (if any); update `README.md` "Known limits" and `ARCHITECTURE.md` when behavior or ownership changes.
10. If a task is blocked by an undecided product question (section 1), use the stated DEFAULT and note it in the report. Do not stop.
11. Never edit generated `src/texture_atlas.hpp` by hand; use `scripts/create_atlas.py`.

---

## 1. Product decisions (defaults the agent uses unless told otherwise)

| # | Decision | Default |
|---|---|---|
| D1 | Game identity | Keep "survival/crafting sandbox" core; pick ONE differentiator before Phase 6 (candidates: realistic terrain/hydrology via `WorldSampler`, automation/electronics using `ws::spice`/`circsim`, exploration of the climate-simulated world). Default: **climate/hydrology-driven world** since it is already the strongest asset. |
| D2 | Platforms | Windows desktop first, Linux second, Android after desktop input is solid. |
| D3 | Multiplayer | Deferred; architecture must not preclude it (Phase 9). |
| D4 | Commercial release | **Assume yes.** This makes the Minecraft texture issue (T0.4) a blocker. |
| D5 | World height | **128 blocks, stored and generated as horizontal 16×16 columns split into two independently addressed 16×64×16 meshing sections.** Selected by the T2.5 equal-volume production benchmark; vertical meshing bounds edit/remesh cost without the record/draw-call cost of 16³ or 16×32×16. |
| D6 | Mod support | No scripting. Data-driven content files only (Phase 7). |

---

## 2. Current state (verified from code)

**What exists and works**
- Sparse world: one `ws::world::ChunkDirectory` of loaded horizontal 16×16 columns, each holding two 16×64×16 sections (world height 128) in dense section-major storage. Generation, saving and eviction remain column-granular; block lookup, mesh jobs, GPU meshes, culling and edit propagation use signed vertical section addresses. The public `ws::world` horizontal-coordinate API is unchanged. `kWorldSizeX`/`kChunkCount`/`chunk_slot()` are gone (T2.2). Legacy/benchmark and production generation stream on bounded `ws::jobs` work (T2.3/T2.4). The current production policy is explicitly finite: one 4096×4096 sampler plan, signed game X/Z in `[-2048,2047]`.
- Terrain: normal Play uses `ws::rgba_terrain_core::WorldSampler` (continental/climate/biome/hydrology/erosion) -> typed region -> `production_terrain.cpp` + shared `terrain_mapping.hpp` -> `Block`/`Biome`. PNG + metadata remain an optional centered 256x256 preview/import path through `terrain_import.cpp`. Staged voxel detail passes are T2.6.
- Greedy CPU meshing with halo snapshot, `AsyncChunkMesher` (bounded address-keyed jobs, revisions, stale-discard, cached terminal results) on the same `ws::jobs` pool as generation. `VoxelRenderer` owns GPU handles and admits at most eight results and 1 MiB per update with 4 MiB bounded carry; one oversized first result makes progress.
- Swept-AABB character controller (`ws::physics3d`), DDA raycast, mining with tools/durability/crack overlay, 24 blocks, 15 recipes, inventory/hotbar, synthesized audio, title/pause/settings menus, benchmark harness with GPU timestamps.
- Good engineering hygiene: layered libs, check_deps, Result errors, roadmap + ARCHITECTURE docs.

**Gaps that block "professional"** (each maps to tasks below)
- Normal Play now streams direct typed `WorldSampler` regions (T2.4), but production is finite at 4096x4096. Larger hydrological worlds remain blocked on cached regional flow graphs. Ten-minute walking, target-GPU frame-time and smooth-streaming acceptance remain open.
- **Native persistence acceptance is incomplete.** T3.1–T3.7 provide versioned chunk/region files, saved-first streaming, bounded asynchronous saves, corruption quarantine, complete player/inventory/time sessions with explicit v1 migration, and stable-ID world create/list/load/rename/delete with conservative recorded-file deletion. Health/survival persistence (T6.4), and the native world-management/edit/quit/relaunch, interrupted-process and one-hour acceptance runs remain open (M6 open).
- No lighting: one fixed directional light + ambient; `emitted_light` declared but unused (M7 open). No day/night cycle, fog, clouds.
- Water is top-surface only: no side walls, flow, swimming, buoyancy.
- No entities, mobs, dropped items, health/hunger, combat, containers, furnaces.
- `apps/voxel_game/src/main.cpp` is a ~1,900-line monolith (`VoxelApp`) mixing menus, input, world IO, gameplay, HUD, audio.
- Terrain uses the packed r3d path: 12-byte `VoxelVertex` with per-vertex atlas tile, at most one mesh per nonempty opaque/cutout/liquid class per vertical section, one combined padded atlas, one directional light and one orthographic shadow map, no instancing/indirect/LOD. Generic and packed meshes share VMA-backed device-local arena blocks with reusable fenced staging, explicit vertex/index offsets, frames-in-flight retirement and fresh-block compaction. Crack/target overlays still use generic 32-byte `Vertex3D`.
- Input: no pointer lock (free-cursor look); Android has no drag-look.
- CI builds `voxel_game` and `test_voxel_logic` on Linux, but roadmap items "verify CPU/GPU suites on CI and target PC" are still unchecked.
- **Legal:** textures are generated from the Minecraft resource pack (README "Texture assets"). Not shippable commercially.

---

## 3. Phases overview

| Phase | Goal | Depends on |
|---|---|---|
| 0 | Baseline, hygiene, legal | none |
| 1 | Decompose `main.cpp` into testable modules | 0 |
| 2 | Chunk streaming (`ws::world`; production currently finite at 4096x4096) | 1 |
| 3 | Persistence (world, player, settings) | 2 |
| 4 | Rendering pipeline for voxels (perf + look) | 2 (can overlap 3) |
| 5 | Lighting, fluids, day/night | 2, 4 |
| 6 | Gameplay depth (entities, survival, content) | 3, 5 |
| 7 | Data-driven content and tooling | 6 |
| 8 | Input, UX, platforms, accessibility | 1 (continuous) |
| 9 | Multiplayer (optional) | 2, 3, 6 |
| 10 | Release engineering | all |

---

## Phase 0 - Baseline, hygiene, legal

- [x] **T0.1 Green baseline.** Build and run `voxel_game`, `test_voxel_logic`, `test_voxel_terrain_import`, `test_rgba_terrain_core`, `test_physics`, `test_gameplay_inventory`, `test_voxel_frame_gpu` (GPU, Windows). Record pass/fail counts and failures in `AGENT_TASKS/reports/<date>-voxel-baseline/REPORT.md`.
- [x] **T0.2 CI coverage.** In `.github/workflows/ci.yml` add missing voxel/terrain test targets (`test_voxel_terrain_import`, `test_rgba_terrain_core`, tool tests) to the Linux job; add `check_deps`. Acceptance: PR CI fails if any of them break.
- [x] **T0.3 Close open roadmap verification items** (M1 "verify CPU/GPU suites", "compare meshing time and edit-time spikes"). Capture a baseline benchmark table (generation ms/chunk, meshing ms/chunk, upload bytes/ms, p50/p95/p99 frame, GPU ms) at render distances 64/128/256 and commit it under `benchmark-results/voxel-baseline/`. All later perf tasks compare against it.
- [x] **T0.4 Replace Minecraft-derived textures (BLOCKER for release).**
  - Extend `scripts/create_atlas.py` to read a configurable asset directory and manifest (block -> tile names) independent of Minecraft file names.
  - Source original or permissively licensed art (own pixel art, CC0 packs); record each asset's license in `apps/voxel_game/assets/LICENSES.md`.
  - Remove the Minecraft pack from docs and scripts; regenerate `texture_atlas.hpp`; keep the compile-time guard that atlas rows match the `Block` enum.
  - Also audit: block names, UI wording and any other Mojang-derived content so the game has its own identity (D1).
- [x] **T0.5 Resolve known-limit docs.** Make `README.md` "Known limits" the live source of truth; each later task edits it.

---

## Phase 1 - Decompose `main.cpp`

Goal: `VoxelApp` becomes a thin shell composing modules that can be unit-tested headless.

- [x] **T1.1 Extract state machine.** `GameState {EntryMenu, Playing, Paused, Inventory, Crafting, Settings}` with explicit transitions and one place that decides cursor/input capture. Replace the repeated `!entry_menu_ && !paused_ && ...` condition chains in `on_event`.
- [x] **T1.2 Extract modules into `apps/voxel_game/src/`:** `input_mapper` (events -> intent struct), `gameplay_session` (world+player+inventory+mining, no UI/GPU), `hud`, `menus`, `world_loader` (wraps `terrain_world_io`), `audio_bridge` (wraps `voxel_audio.hpp`). `main.cpp` keeps only `ws::ui::App` hooks.
- [x] **T1.3 Headless session test.** `gameplay_session` can be driven by scripted input intents with no window/GPU: walk, jump, mine, place, craft. Add to `test_voxel_logic` or a new `test_voxel_session`.
- [x] **T1.4 Frame-time guard.** Keep `perf.hpp` counters; verify no regression vs T0.3 baseline. (Counters kept and still printed by the bench; no regression: llvmpipe half recorded in the T1.2 report, hardware half under `benchmark-results/voxel-baseline/`.)

Acceptance: `main.cpp` < 500 lines; behavior unchanged; tests from T0.1 still pass.

---

## Phase 2 - Chunk streaming (ROADMAP M4 + M5; finite production plan)

- [x] **T2.1 Create `libs/world` (`ws::world`).** Move generic chunk storage out of `ws::gameplay` as a deliberate API migration (not a copy): coordinates (`ChunkCoord`, `BlockCoord`, floor-div/mod helpers), chunk revisions, dirty flags. Add `libs/world/CLAUDE.md`. Keep a thin alias in `ws::gameplay` for one release then remove. (Header-only `ws::world` (coords/chunk_state/chunked_grid3d, core-only, `libs/world/CLAUDE.md`); `ChunkedGrid3D` MOVED verbatim out of ws::gameplay with ws::gameplay keeping a one-release alias pinned by `test_chunked_grid_alias.cpp`; the alias is removed in the release after T2.1 lands. The floor-division helpers are the part that matters for T2.2: a streaming world has no bounds check to reject x < 0 before a truncating division.)
- [x] **T2.2 Sparse chunk directory.** Replace fixed `kWorldChunksX/Z` and `ChunkedGrid3D<..., 16, 16, ...>` with a hash-map directory of loaded chunks + dense contiguous per-chunk storage. Remove `kWorldSizeX/Z`, `kChunkCount`, `chunk_slot()`, and `column_metadata_` as fixed arrays; per-column metadata moves into the chunk. (Landed as `ws::world::ChunkDirectory<Chunk>`: a sparse address -> chunk map with dense storage INSIDE each chunk. One deliberate deviation from the plan's wording - ordered `std::map` (z-major) rather than a hash map - because the renderer walks the loaded set every frame and a hash order would make the same build produce a different draw sequence. `World` is now a `ChunkDirectory` plus its block/column payload: reads never materialize a chunk, writes refuse an unloaded one, the collision grid's extent is the loaded box, and the mesher/renderer index by address instead of slot. `kWorldSizeX/Z`/`kChunkCount`/`chunk_slot()`/`upload_cursor_`/`column_metadata_` are gone; the 16x16 region the loader fills is now `kSeedChunksX/Z` - explicitly a loader choice, not an extent (T2.4 and T2.8 retire it).)
- [x] **T2.3 Chunk lifecycle state machine:** `absent -> requested -> generating -> resident -> dirty -> meshing -> ready_to_upload -> saving -> evictable`. Bounded per-frame generation/unload work. Run generation on `ws::jobs::JobSystem` (priorities by distance to player, cancellation when chunks leave range). `AsyncChunkMesher` now uses the same pool; legacy/benchmark streaming landed in T2.3 and production direct sampler streaming followed in T2.4.
- [x] **T2.4 Generate directly from `WorldSampler` regions.** Normal Play consumes typed 16x16 `generate_rgba_region()` regions and reconstructs owned chunks directly; no PNG participates. Baseline/eroded whole-plan hydrology is initialized once per sampler/plan and shared by copies. Signed game coordinates map into one finite 4096x4096 plan (X/Z `[-2048,2047]`); admission rejects out-of-plan chunks and terminal out-of-plan Results are discarded once. Shared-edge identity, exact chunk/canonical-volume equality, signed streaming past 256x256, cancellation and unloaded-world independence are covered headlessly. The optional centered 256x256 PNG preview/import remains separate. Larger worlds still require cached regional flow graphs. Full phase walking/performance acceptance remains open.
  - Hydrology/erosion currently runs a whole-world pass only up to a 1M-cell routing grid; define the large-world strategy (regional tiles with cached flow graphs - ROADMAP section 7 items) before enabling worlds larger than that. Until then cap world size and document it.
- [x] **T2.5 Chunk layout decision by benchmark.** Four rotated Release rounds compared 16³, 16×32×16, 16×64×16 and 16×128×16 over the same seed `0xC0FFEE`, production-derived fixed camera and 64×64×128 = 524,288-cell resident source. All layouts emitted surface area 18,745. D5 selects a 128-high column made of two independently meshed 16×64×16 sections: 79 total/48 visible draws versus 121/71 for 16³ and 99/60 for 16×32×16, with median total mesh 95.154 ms and worst-section mesh 5.270 ms versus 99.452/8.472 ms for 16×128×16. Vertical halo snapshots, independent section jobs/dirty masks, vertical edit propagation and section-granular GPU replacement are real production code, not benchmark branches. Generation/eviction stay column-granular. The three-run distance-64 Radeon regression retained identical visible geometry/draws and GPU timing but measured the expected startup-mesh overhead; target-GPU acceptance remains open. Numbers and protocol: `apps/voxel_game/ARCHITECTURE.md` and `AGENT_TASKS/reports/2026-12-08-voxel-t25-chunk-layout/REPORT.md`.
- [x] **T2.6 Staged generation passes (M4).** Six pure ordered passes consume one validated sampled-column cache: terrain/climate -> biome surface -> caves -> ores -> decorations -> fluid fill. A table-derived seven-cell halo (geometry + support radii) covers surface slopes and off-chunk feature support; finite-plan edges clip requests. Compiled ore and decoration tables drive global-coordinate fields and deterministic region-seeded trees/ruins/villages, globally sorted z/x/rule with primary geometry before secondary geometry and owner-only writes. Every generated chunk and the preview metadata carry generator version 2 / content version 1; Phase 3 still owns migration policy. Headless tests cover every pass, shared edges, structures on four borders/corners, signed coordinates, cancellation, metadata parsing, no accidental save-dirty marking and forward/reverse byte identity. Implementation and measurement record: `AGENT_TASKS/reports/2026-12-08-voxel-t26-staged-generation/REPORT.md`. Full Phase 2 walking/performance acceptance remains open.
- [x] **T2.7 Determinism test.** One signed 5x5 production area (seed `0xC0FFEE`) is canonicalized cold, then reproduced by an independently pre-warmed sampler, real copied samplers, and 20 seeded request orders at each of 1, 2, 4 and default `ws::jobs` worker counts: 2,000 matrix chunks integrated in actual completion order. Exact comparisons cover blocks/structures, column metadata, mesh masks, lifecycle/revision/dirty state and generator/content versions. Pre-cancelled retry and actual owner-thread `World` eviction/reload also reproduce canonical content; streaming's expected lifecycle transition is checked separately. Report: `AGENT_TASKS/reports/2026-12-09-voxel-t27-determinism/REPORT.md`. Full Phase 2 walking/performance acceptance remains open.
- [ ] **T2.8 Spawn and boundaries.** Implementation landed for deterministic final-content spawn probing without World residency, open-sky/support/body/feature-clearance checks, plan-clipped 3×3 entry residency and real loading progress, collision-solid unloaded/below-world/out-of-plan movement, and a separate non-targetable unloaded-cell interaction policy. `WS_VOXEL_BENCH_MODE=walk` plus `capture_walk.ps1` records wall-time frame percentiles, owner-thread queues, position and process memory; its default regression duration is 120 seconds. Headless tests cover deterministic spawn, all plan corners, signed movement, cancellation/retry and unloaded collision versus raycasts. **Acceptance remains open:** the completed 120-second Radeon R7 200 run stopped against a terrain wall after 43.195 blocks, recorded 18 wall frames over 50 ms (maximum 118.252 ms), then settled into a stationary memory/queue plateau. It is not continuous walking, no-stall or target-GPU evidence. Report: `AGENT_TASKS/reports/2026-12-09-voxel-t28-spawn-boundaries/REPORT.md`.

Acceptance: player can walk in one direction for 10 minutes with stable frame time (p99 <= target, section 11), memory bounded by render distance, no seams, no stalls on chunk load. A shorter local regression is useful evidence but does not replace this gate; position and queue activity must demonstrate actual movement for the run.

---

## Phase 3 - Persistence (ROADMAP M6)

- [x] **T3.1 Chunk file format** (`libs/world/FORMAT.md`): the app-owned VXCH v1 codec stores explicit little-endian magic/version/header fields, signed coordinates, generator/content versions, dimensions, exact payload lengths and CRC-32 checksums. It preserves block cells plus biome/feature metadata, uses deterministic first-appearance palettes with LSB-first bit-packed indices, and selects four-byte RLE runs only when the complete payload is strictly smaller. Decoding validates bounded lengths, checksums, palettes/indices/runs and metadata before allocating a `Chunk`; native owner state, meshes and rebuildable lighting are excluded. Text golden vectors and malformed/truncated-input tests pin the bytes. Live region I/O, adoption, migration and edit/save/reload acceptance remain T3.2+; report: `AGENT_TASKS/reports/2026-12-09-voxel-t31-chunk-codec/REPORT.md`.
- [x] **T3.2 Region files:** app-owned VXRG v1 stores sparse 32x32-chunk regions (`r.<x>.<z>.vxr`) with signed identity, a checksummed 1,024-entry directory and complete VXCH records in canonical contiguous slot order. Signed mapping uses `ws::world::floor_div/floor_mod`; embedded coordinates must match their slots and trailing/truncated/noncanonical data is rejected. Every disk verb goes through `ws::settings::FileSystem`: saves remove stale temporary files, validate all previous records, preserve untouched VXCH bytes and rebuild through temporary-file + atomic replacement. Fake-FS tests cover short reads/writes, failed rename/cleanup, sparse/negative lookup, malformed directories, trailing bytes and preservation of the previous valid region. The store was not connected to live Play at T3.2 delivery; T3.3 has since connected saved-first reads and T3.4 bounded asynchronous saves. T3.5 has since added live quarantine/recovery; the phase edit/quit/relaunch/interruption/one-hour acceptance remains open. Report: `AGENT_TASKS/reports/2026-12-09-voxel-t32-region-files/REPORT.md`.
- [x] **T3.3 Save-only-edited policy.** Normal Play acquires chunks through saved-first worker reads under `saves/seed-<seed>/regions`; only `RegionError::not_found` permits unconditional generation. Without T3.5's recovery handler, corrupt, unsupported and incompatible saves remain explicit errors and are never silently replaced; I/O failures always remain errors. App-owned `edit_revision` advances on every real cell edit, independently of generic dirty-flag revision coalescing; successful writes acknowledge only the snapshotted revision, so a newer edit stays `kSave`-dirty and unsaved chunks remain eviction-protected. Generated and loaded chunks adopt save-clean and owe mesh work. VXCH generator/content versions must match the active world identity (currently 2/1); there is no implicit migration, and no previous production persistence release requires one. Origin counters distinguish saved/generated loads. Focused fake-FS tests cover hits/misses, repeated edits, edits during writes, failed-write retry, incompatibility/corruption and origin-aware adoption. At T3.3 delivery the synchronous save primitive was not yet scheduled by Play; T3.4 has since connected bounded asynchronous autosave/pause/exit, directory preparation and recovery ordering. The phase edit/quit/relaunch and other acceptance gates remain open. Report: `AGENT_TASKS/reports/2026-12-10-voxel-t33-saved-source/REPORT.md`.
- [x] **T3.4 Async bounded I/O.** `ChunkSaveService` owns a dedicated one-thread `ws::jobs::JobSystem` (a job-group label alone would not isolate disk I/O). Normal Play snapshots at most eight save-dirty chunks per batch on the owner and independently integrates at most two outcomes per update; all serialization, region/session writes, directory preparation and recovery operations run on that worker. Five-second autosave, nonblocking pause drain and blocking orderly-exit flush use exact edit/saved revisions, preserve newer edits and prevent unsaved eviction. Commit order is recovery content -> marker -> region commits -> session commit -> owner acknowledgement -> recovery cleanup after the full drain. Failed writes retain old files and dirty revisions, back off ordinary retries and report non-fatally; cancellation joins without false acknowledgement. Focused fake-filesystem tests cover edits during I/O, stale completions, independent caps, cancellation/join, autosave/pause/exit and every commit/cleanup failure. T3.5 and T3.6 have since added live quarantine and complete versioned sessions; native edit/quit/relaunch, interrupted-process and one-hour save acceptance remain open. Report: `AGENT_TASKS/reports/2026-12-10-voxel-t34-async-saves/REPORT.md`.
- [x] **T3.5 Corruption recovery:** production's opt-in saved-source handler classifies truncated/corrupt/unknown-version and incompatible generator/content records as recoverable, generates on a streamer worker and hands the immutable replacement to the existing single disk worker. That worker rechecks a racing healthy target, validates and stages the complete recovered region, renames the original to a fresh `.corrupt[.n]` path, activates through `<region>.recover` + `.tmp`, and attempts rollback if activation fails. Independently valid sibling VXCH records are preserved; malformed containers salvage no untrusted offsets. The disk worker reloads and returns the owned durable chunk before the streamer may return it for owner adoption; no streamer-side reread races another recovery. A bounded/coalesced eight-second owner-thread HUD/log notice is nonfatal. No-handler sources and all I/O failures remain hard errors; there is no implicit migration. Ten focused cases include bounded truncation/bit-flip/malformed-directory sweeps, injected staging/quarantine/activation/rollback failures, concurrent incidents and no-adoption-on-failure. Each rename is atomic, but the quarantine/activation pair is not one transaction. Native edit/quit/relaunch, forced-process interruption, visual-notice and one-hour save acceptance remain open. Report: `AGENT_TASKS/reports/2026-12-10-voxel-t35-corruption-recovery/REPORT.md`.
- [x] **T3.6 Player/world save:** version-2 `ws::settings::json` stores exact position/velocity/yaw/pitch, every inventory slot including tool wear, selected hotbar, game time, settings overrides, world name/creation timestamp and seed/generator/content identity. Explicit v1 migration supplies defaults without fabricating a saved pose; unknown root/nested fields survive. Malformed/newer/incompatible sessions fail closed without overwrite; unsafe/nonfinite-after-narrowing poses retain other progress and use safe spawn. Production adopts a worker-loaded session before streaming/saving, streams its saved X/Z and restores only a resident, collision-clear exact pose, permanently falling back to safe spawn otherwise. The save service copies immutable sessions, saves clean worlds when pose/time change, and guarantees a changed final snapshot follows an older active batch while deduplicating an identical one. Tests cover every field, migration, malformed values, rejected-load no-overwrite and deterministic edit/quit/relaunch of blocks, pose, inventory and time. Native production-process relaunch, forced-process interruption, visual restoration and one-hour acceptance remain open. Report: `AGENT_TASKS/reports/2026-12-11-voxel-t36-session-persistence/REPORT.md`.
- [x] **T3.7 World management UI:** create / list / load / rename / delete worlds, last-played timestamp, seed entry (existing seed controls reused). Stable numeric IDs own save paths; native delete confirmation runs on the catalog worker, deletion is restricted to recorded files, and legacy seed-derived saves can be indexed without moving them. Native interactive confirmation and the acceptance runs below remain open.

Acceptance: edit, quit, relaunch -> identical world; kill -9 mid-save -> no corruption; 1-hour session saves without frame spikes above budget. These real-process/long-running gates remain open; headless deterministic reconstruction is not a substitute.

---

## Phase 4 - Voxel rendering pipeline

Context: `r3d` is a generic lit-mesh path. For a voxel game at long view distances it is the main ceiling. Keep the workspace rule: Vulkan details stay inside ws libs.

- [x] **T4.1 Profile first.** Three-run Release captures at 128/256/512 record draws, geometry, upload bytes, CPU costs, process memory and whole-command-buffer Vulkan GPU times. The standard 512 capture is explicitly a still-streaming transient; extended 83-second runs settle it at 7,988 draws, 682,388 triangles, 13.583 ms update p95, 18.721 ms wall p95 and 6.587 ms GPU p95 on the Radeon/i3 regression host. Top costs are owner-thread update work, tile-mesh/draw fragmentation and streaming mesh/upload volume. The declared acceptance class is 1080p/60 FPS on a 2020-or-newer 6 GB GTX 1660 / RX 5600-class GPU; that execution remains open. Data: `benchmark-results/voxel-t41/README.md`; report: `AGENT_TASKS/reports/2026-12-13-voxel-t41-profile/REPORT.md`.
- [x] **T4.2 Packed voxel vertex.** `ws::ui::r3d` now owns a 12-byte `VoxelVertex` (three section-local `u16` positions, byte UV repeats, tile/face/AO/light), 32-bit indices, typed generation-counted handles and packed create/destroy/draw APIs and generated main/shadow pipelines; generic 32-byte `Vertex3D` users are unchanged. One shared minimum-corner conversion preserves the mesher's positions/winding and is pinned by real-mesher tests plus 76 direct GPU assertions, including byte-identical packed/generic actual-world readback and application horizon/turn checks. Twelve accepted Release captures from one corrected build reduced settled-512 identical-topology upload bytes by 52.63% and peak private process memory from 870.117 to 719.391 MiB. Settled update/wall/GPU p95 is 14.007/19.138/6.954 ms versus 13.583/18.721/6.587 ms; the 5.57% GPU p95 regression and transient standard-512 regressions are documented, not hidden. Packed-shadow correctness on the old AMD driver and declared-target acceptance remain open. Data: `benchmark-results/voxel-t42/README.md`; report: `AGENT_TASKS/reports/2026-12-15-voxel-t42-packed-vertex/REPORT.md`.
- [x] **T4.3 One mesh per chunk per render class** (opaque/cutout/liquid) with an atlas + per-vertex tile ID instead of one draw per tile. The mesher emits three class-indexed outputs, retains only nonempty GPU classes and never merges different tiles into one greedy quad. A padded combined atlas, continuous-UV LOD/gutter cap and chunked/bindless shader variants preserve mixed-tile sampling. Opaque writes depth; cutout then liquid use stable far-to-near order without depth writes. CPU and both-tier Vulkan tests cover exact tiles, mixed materials, occlusion, empty classes, total ordering and <=3 draws per visible section. Settled-512 draws fall 65.70% and update/wall p95 improves 12.03%/24.36% with GPU p95 +0.26%; settled 128/256 update/wall/GPU regressions and transient-512 GPU regression are documented and remain reference-host costs, not target acceptance. Buffers remained host-visible at this stage; T4.4 replaces that storage separately. Declared-target frame/hitch, packed-shadow, production-streamer/native and other external gates remain open. Data: `benchmark-results/voxel-t43/README.md`; report: `AGENT_TASKS/reports/2026-12-15-voxel-t43-render-classes/REPORT.md`.
- [x] **T4.4 Device-local buffers + staging.** `ws::gfx` has explicit host-write/device-local profiles and a Vulkan-free VMA-backed arena with large shared blocks, stable IDs, reusable fenced staging and fresh-block compaction. r3d binds explicit vertex/index offsets in main/shadow draws and retires suballocations and replaced whole buffers separately after frames in flight. The app admits at most eight results and 1 MiB per update with 4 MiB bounded carry and oversized-first progress; stale results cost zero upload bytes, terminal results stay cached until admitted, and a failed multi-class replacement preserves the old complete section. Pure allocator/budget/cache/idle tests and both-tier real-GPU growth/offset/compaction/retry coverage pass. Twelve accepted Release captures keep settled-512 draws at 2,740 and GPU p95 at +0.26%, but update/wall p95 regresses 42.20%/34.68%; settled-128 and transient-512 CPU p95 regressions are also documented and unresolved. This is structural completion, not target-GPU or uniform performance acceptance. Data: `benchmark-results/voxel-t44/README.md`; report: `AGENT_TASKS/reports/2026-12-16-voxel-t44-device-local-uploads/REPORT.md`.
- [x] **T4.5 Vertex AO + smooth lighting hooks.** The CPU mesher probes each visible face's exterior side/diagonal cells for four-corner AO, preserves AO/reserved-light bytes through the unchanged packed layout, and uses complete signatures in greedy compatibility: nonuniform faces remain 1x1, equal uniform faces merge, and flat AO3/light0 planes keep exact old geometry. A deterministic deduplicated 27-cell edit neighborhood covers diagonal/vertical seams. Packed shaders interpolate AO in location-0 normal `w` and apply `0.45 + 0.55 * AO/3`; generic meshes and reserved light stay unchanged. Headless golden/halo/merge/edit tests and both-tier numeric real-GPU readback pass. Twelve final Release captures retain 2,740 settled-512 draws but raise triangles 105.78%, GPU p95 36.31%, startup packed bytes 112.07%, meshing time 24.16% and peak private process memory 73.52%; all p95 regressions, the transient standard 512 and four rejected separate-varying device-loss captures are documented. Phase-5 propagation, declared-target/native/long-soak and other external gates remain open. Data: `benchmark-results/voxel-t45/README.md`; report: `AGENT_TASKS/reports/2026-12-17-voxel-t45-ao-light-keys/REPORT.md`.
- [x] **T4.6 Measured culling:** per-section frustum culling remains first; workers now reduce each immutable section snapshot to non-occluding component face connections, and the owner flood retains independent entry-face visits with bounded per-section scratch, retained queue capacity and epoch wrap handling. Missing/pending neighbors, blocked cameras and disabled mode conservatively restore all frustum-visible geometry; exposed surface scenes skip the flood. Geometry, stable map-owned metadata and mesh links commit together after successful upload. CPU and both-tier Vulkan tests cover visible/leaky/enclosed/tunnel cases, independent entries, pending fallback, exact sealed pixels and failure preservation. Three final standard/sealed/settled A/B runs per group show sealed 128/256 p95 wins and settled 512 wall/GPU wins, while transient sealed update p95 and all terrain CPU tails retain documented regressions. Draw submission is not the remaining top cost, so indirect draws were not added. Two rejected extended `VkResult -4` attempts and one incomplete diagnostic run are recorded without a speculative cause. Declared-target, native, moving/edit, per-pass, long-soak and device-matrix acceptance remain open. Data: `benchmark-results/voxel-t46/README.md`; report: `AGENT_TASKS/reports/2026-12-18-voxel-t46-measured-culling/REPORT.md`.
- [ ] **T4.7 LOD / distant terrain.** Distant chunks use a coarser mesh (merge 2x2/4x4 columns) or a heightfield impostor from `WorldSampler`, so view distance can be 8-16+ chunks cheaply. Seamless transition with skirt geometry.
- [ ] **T4.8 Water:** side walls, depth-based tint, animated surface (shader time uniform), underwater fog/tint, correct sorting (liquid pass after cutout), no depth-write.
- [ ] **T4.9 Atmosphere:** distance fog, sky gradient with sun/moon disc, clouds, biome grass/foliage tint (the atlas currently bakes a temperate tint; move to per-vertex biome tint using column metadata).
- [ ] **T4.10 Shadows:** replace the single fitted ortho shadow map with cascaded shadow maps (2-3 cascades) or drop shadows in favor of baked AO + light; decide using the existing `benchmark-results/shadows` experiments (`shadow_optimization_plan.md`).
- [ ] **T4.11 Frame-time budget gate.** After each task rerun the T0.3 protocol; no regression in p95/p99.

Acceptance: >=16 chunks view distance at 60 FPS on target mid-range GPU (define in section 11), draw calls and upload bytes per frame bounded and reported by `perf.hpp`.

---

## Phase 5 - Lighting, fluids, day/night (ROADMAP M7)

- [ ] **T5.1 Light storage:** per-cell sunlight (4 bit) + block light (4 bit) in chunk storage; `BlockDef::emitted_light` becomes live (torches, lava, glowstone-like block).
- [ ] **T5.2 Propagation:** BFS flood-fill with queues for add and remove, across chunk borders, incremental on edits (never scan the world per frame). Bounded work per frame, carried over to next frame.
- [ ] **T5.3 Mesher integration:** per-vertex light + smooth lighting; remesh neighbors when light changes cross borders.
- [ ] **T5.4 Day/night cycle:** game time drives sun direction, sky color, ambient, fog color, star/moon; sunlight value scales with time of day in the shader (not by re-propagating light).
- [ ] **T5.5 Fluids:** source/flowing states with levels, gravity-first then lateral spread, scheduled tick queue with bounded work per tick, water/lava interaction (obsidian/stone), infinite-source rule decided in D-design. Persist fluid state.
- [ ] **T5.6 Swimming/buoyancy:** character controller gets a `Medium` (air/water) state: reduced gravity, swim up/down, breath/drowning hook, movement sounds, underwater overlay.
- [ ] **T5.7 Block-update system:** neighbor update notifications (sand/gravel gravity, tree decay, torch support removal) via a bounded scheduled-tick queue.
- [ ] **T5.8 Tests:** light propagation and removal across chunk borders; fluid spread determinism; tick budget never exceeded.

---

## Phase 6 - Gameplay depth

- [ ] **T6.1 Entity framework (headless, in `ws::gameplay` or new `ws::entity`):** ECS or dense-array entity store, transform, velocity, AABB, health, simple components; fixed-timestep simulation (e.g. 20 Hz) decoupled from render with interpolation.
- [ ] **T6.2 Entity physics:** reuse `VoxelGrid3D` swept-AABB for non-player entities (no Jolt per entity); Jolt only for special dynamic props if needed.
- [ ] **T6.3 Dropped items:** break block -> item entity with pickup radius, merge, despawn timer; inventory drag/drop out.
- [ ] **T6.4 Survival loop:** health, damage (fall, drowning, lava), death/respawn, hunger/food (optional), armor (optional), difficulty setting.
- [ ] **T6.5 Mobs:** spawn rules by biome/light/time, despawn, simple state-machine AI (idle/wander/chase/flee), voxel pathfinding (A* on walkable columns with step height), melee combat, drops. Start with 2 passive + 2 hostile types.
- [ ] **T6.6 Block entities:** sparse metadata keyed by block coordinate for chests, furnaces, signs; container UI; persistence in chunk files.
- [ ] **T6.7 Content expansion:** replace placeholder drops (gravel/clay/snow/ice/etc. currently drop dirt) with real items; add farming (crops with growth ticks), more tools/armor, doors/stairs/slabs (non-cube block shapes: extend `RenderClass` and mesher with partial-block models and shaped collision in `VoxelGrid3D`), torches, beds/spawn point.
- [ ] **T6.8 Crafting UX:** recipe book with search, shaped recipes in a grid (currently shapeless), recipe unlock hints.
- [ ] **T6.9 Audio:** footsteps per material, ambient biome loops, music director, mob sounds, underwater low-pass, volume buses wired to settings. Use `ws::audio` and the existing `voxel_audio.hpp` reflections.
- [ ] **T6.10 Particles:** block-break particles, water splashes, weather (rain/snow driven by `WorldSampler` climate: this is where D1's differentiator shows).
- [ ] **T6.11 Progression/goals:** at least one long-term goal (exploration milestones, boss, or automation tech tree) per D1.

---

## Phase 7 - Data-driven content and tooling

- [ ] **T7.1 Content files** (JSON/TOML) for blocks, items, tools, recipes, biomes decorations, ores, loot tables, mob definitions, loaded at startup into compact tables (`kBlockDefs` becomes generated or filled at load; hot loops still index by ID, no string lookups, no virtual dispatch).
- [ ] **T7.2 Validation:** loader returns `Result` with precise error paths; content tests reject duplicate IDs, missing textures, unreachable recipes.
- [ ] **T7.3 Hot reload** of content and shaders in debug builds.
- [ ] **T7.4 Dev tools:** in-game debug overlay (chunk borders, light, AO, mesh stats, queue depths), command console (`ws::app` command registry already exists: reuse it), teleport/time/give/fill commands, world map viewer from `maps.json`.
- [ ] **T7.5 Resource packs** (replace textures/sounds by folder) only if D4 plans community content; atlas packing at runtime.

---

## Phase 8 - Input, UX, platforms, accessibility (continuous)

- [ ] **T8.1 Pointer lock seam** in `ws::ui`/`ws::input` (known limit: free-cursor look). Raw mouse deltas, cursor hide/capture, release on pause. Add tests via the input event types.
- [ ] **T8.2 Rebindable controls** through `ws::app` shortcut resolver + keymap editor (libs/app has chords, contexts, rebinding via settings) instead of hard-coded keys; gamepad support.
- [ ] **T8.3 Settings:** render distance, FOV, shadows, vsync, resolution/fullscreen, UI scale, mouse sensitivity, audio buses, language; persisted via `ws::settings` with constraints and observers (existing).
- [ ] **T8.4 Android:** drag-look, virtual joystick, on-screen buttons, touch break/place hold, lifecycle (suspend/resume saves), performance preset by device, APK via `tools/package-android.ps1 -App voxel_game`.
- [x] **T8.5 Localization:** app-private generated UTF-8 resources ship complete English and PT-BR tables with English fallback, checked positional placeholders and safe bounded formatting. HUD/menus/statuses/item names use the table; the settings language persists in session JSON and applies immediately. The existing r2d face stack/lazy glyph API prepares every shipped codepoint, accented pixel-font headings use real-font fallback, and world-browser jobs retain their submission locale. Tests cover missing keys, placeholder parity, UTF-8/truncation, real-face glyph coverage, footer/settings layout, language persistence and worker-locale stability. The requested Slate & Moss visual patch is integrated without losing those behaviors. Native rendered language-switch/visual acceptance remains open. Report: `AGENT_TASKS/reports/2026-12-12-voxel-t85-localization/REPORT.md`.
- [x] **T8.6 Accessibility:** 75–200% UI scaling uses one logical-camera/inverse-pointer transform; standard/colorblind-safe palettes cover UI, target and crack feedback while retaining non-color cues. A bounded localized caption queue mirrors positional break/place events independently of audio output. Reduced motion freezes decorative crack stages without changing mining semantics, and press-edge toggle mining/sprint reset on modal input. All ten settings rows support keyboard focus/adjustment/activation and bounded scrolling. Session persistence keeps old-save compatibility, strict new-field validation and unknown-field retention; headless tests cover geometry, contrast, captions, toggles, keyboard behavior and persistence. Native high-scale fixed-panel layout/readability, audible/caption, screen-reader and user acceptance remain open; gamepad/rebinding remains T8.2. Report: `AGENT_TASKS/reports/2026-12-13-voxel-t86-accessibility/REPORT.md`.
- [ ] **T8.7 Polish:** main menu background (preview world), loading screens with real progress (job progress is coalesced already), splash, pause screen, tooltips, inventory drag-and-drop with split/merge stacks. A separate selective visual patch adds atlas-derived isometric block icons, HUD/crafting readouts, default slider ticks and decorative title/menu treatments, all integrated with localization and Reduced motion; it does not complete these T8.7 behaviors or native visual acceptance. Report: `AGENT_TASKS/reports/2026-12-13-voxel-visual-patch/REPORT.md`.

---

## Phase 9 - Multiplayer (optional; decide D3)

- [ ] **T9.1 Authority split:** make single-player run an integrated server in-process (same code path as dedicated). Simulation (`gameplay_session`, entities, world edits) is deterministic server-side; client sends intents only.
- [ ] **T9.2 Protocol on `ws::net`** (framed TCP/UDP exists): versioned handshake, chunk streaming with compression (reuse T3.1 payloads), block-edit deltas, entity snapshots with interpolation, client-side prediction + reconciliation for the player.
- [ ] **T9.3 Dedicated server app** (`apps/voxel_server`), headless: no `ws::ui`/`gfx`; uses `world`, `gameplay`, `net`, `jobs`, `settings`.
- [ ] **T9.4 Lobby/LAN discovery** (`ws::net` already has LAN discovery), then optional relay (`chatter` has a relay smoke test to learn from).
- [ ] **T9.5 Security basics:** server validates reach/mining/placement/inventory, rate limits, authentication token, ban/kick, map-size limits.

---

## Phase 10 - Release engineering

- [ ] **T10.1 Packaging:** Windows installer/zip, Linux archive, Android AAB; versioning (semver) shown in the main menu; build info in logs.
- [ ] **T10.2 Crash handling:** minidump/backtrace on crash, last-log capture, save-recovery prompt on next launch (`ws::platform` autosave recovery).
- [ ] **T10.3 Logging/telemetry (opt-in):** frame-time percentiles, hardware, crash reports; privacy policy and consent screen.
- [ ] **T10.4 QA matrix:** Windows 10/11 x NVIDIA/AMD/Intel, Linux, 3+ Android devices; low-end GPU preset; soak test (2h run, memory flat); save-compat tests across versions.
- [ ] **T10.5 Legal/store:** project name and trademark check (avoid confusingly similar names), asset license ledger (T0.4), third-party notices (Jolt, Box2D, OpenAL Soft, GLFW, volk, VMA, Dear ImGui, ImPlot, libuv, tl::expected, etc.), EULA/privacy, age rating, store pages/trailer.
- [ ] **T10.6 Documentation:** player guide, modding guide (if T7.5), contributor docs, changelog.

---

## 11. Quality gates (a phase is "done" only when all hold)

- All tests in T0.1 plus new ones pass in CI (Linux) and on Windows (GPU suite).
- `check_deps` green; no third-party headers leaked.
- Performance budget on the T4.1-declared target class (1080p/60 FPS, 2020-or-newer 6 GB mid-range GPU in the GTX 1660 / RX 5600 performance class): p95 frame <= 16.7 ms and p99 <= 25 ms at the default render distance, no hitches > 50 ms from chunk load/save/mesh, memory bounded. The available Radeon R7 200 and llvmpipe captures are regression evidence only.
- No regression versus the stored benchmark baseline (>5% p95 slower needs written justification).
- Save compatibility: a world saved by the previous tagged build loads in the new build (once Phase 3 ships).
- README "Known limits" updated; roadmap checkboxes ticked.

## 12. Suggested order of execution (first 10 tasks)

1. T0.1, T0.3 (baseline numbers)  2. T0.4 (texture license blocker, runs in parallel)  3. T0.2  4. T1.1-T1.3  5. T2.1-T2.3  6. T2.4-T2.5  7. T3.1-T3.4  8. T4.1-T4.4  9. T5.1-T5.3  10. T6.1-T6.3

Report format for every task: what changed, files touched, commands run, pass/fail counts, before/after benchmark numbers, docs updated, follow-ups. Save reports under `AGENT_TASKS/reports/<date>-<task-id>/REPORT.md` (same convention as the existing typed-map validation task).
