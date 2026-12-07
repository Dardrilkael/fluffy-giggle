# T1.2/T1.3/T1.4 - Decompose main.cpp, headless session test, frame-time guard

Date: 2026-12-06

## T1.2 - The module extraction

`main.cpp` went from 1,869 lines to **464** (the acceptance target was
< 500): it now keeps only the `ws::ui::App` hooks (setup, the frame's
module wiring, the fixed-tick dispatch). The behavior lives in eight
new app-owned modules, each owning one seam:

| Module | Lines (hpp/cpp) | Owns |
|---|---|---|
| `input_mapper.hpp` | 190 | GLFW key/button state + mouse events into one `Intents` struct; the look-delta accumulator; the modal click latch |
| `gameplay_session.hpp/.cpp` | 100 + 236 | world + player + inventory + hotbar + mining; world edits and sounds queue out as plain event vectors (no UI, no GPU, no audio device) |
| `game_state.hpp` (T1.1) | 110 | the UI state machine |
| `hud.hpp/.cpp` | 96 + 175 | crosshair, mining bar, hotbar, stats painting + the fps counter |
| `menus.hpp/.cpp` | 150 + 514 | entry/pause/settings/inventory painting + the engine-free click resolution (`entry_click`, `inventory_click`, `settings_click`) |
| `screens.hpp/.cpp` | 90 + 309 | the per-state frame bodies over a `Context` module bundle |
| `world_loader.hpp/.cpp` | 89 + 168 | seed, saved-map lookup, async PNG generation job, preview files, the `WS_VOXEL_TERRAIN_*` env import |
| `audio_bridge.hpp/.cpp` | 70 + 82 | the sound events to the device (synthesized PCM + early reflections) |

Supporting moves: the item vocabulary helpers became `item_defs.hpp`
(`icon_tile` now derives from the atlas's own `(block, face)` table, so
an icon can never drift from world geometry); the crack overlay's
mesh/textures/draw moved into `renderer.hpp/.cpp` (its assets live on
`VoxelRenderer`, loaded at setup - never in the constructor, the GPU
context does not exist yet); the bench config print became
`bench::begin_run`.

Behavior preservation notes (each deliberate):
- The overlay keys keep the original frame semantics: esc toggles pause
  and re-anchors the look accumulator; P/E/C route through the state
  machine's own gating (the machine no-ops exactly where the old frame
  early-returned); the modal frame draws in the SAME tick the key
  opened it (the old flow did - no blank frame).
- The cursor mode is synced on change only (the old code set it at
  each transition site; the resulting modes are identical).
- The one bug found and fixed during T1.4: the refactored `generation_ms`
  initially absorbed spawn+rebuild time (1,253 ms vs the baseline 313);
  the measurement point was restored to the original location and the
  startup numbers match the baseline again.
- Latent upstream bug fixed in passing: the opt-in GPU frame harness
  (`WS_VOXEL_GPU_TESTS`) still called the pre-rewrite 2-arg
  `CharacterController::spawn(World3D&, Vec3)` and `tick(..., World3D&)`
  - it never compiles in CI, so the drift went unnoticed (same class of
  gap as the T0.1 finding). Updated to the current grid-based API.

## T1.3 - The headless session suite

`tests/test_voxel_session.cpp` (13 cases, 17,889 assertions) drives the
session by scripted intents with no window/GPU: starter supplies +
hotbar selection rules, spawn-on-dry-land, walking into a wall (never
inside a solid cell, never through the wall), jump apex + landing,
mining a block underfoot (drop credited, chunk-edit events name the
cell, the break sound queues, the drains are one-shot), placement
(the entombment rule refuses the feet cell; a deterministic wall target
makes the place path terrain-independent), crafting (planks from wood;
sand exhaustion refuses the 5th craft), a hotbar swap cancelling the dig
(re-arming while held, per the mining API's own contract), the input
mapper's raw-key translation (intents, look accumulation + reset, modal
click capture, the scripted-bench override), the menus' engine-free
click resolution (inventory hotbar/bag/craft rows; entry buttons, seed
controls, disabled-while-generating), and a scripted-replay determinism
check. Registered in CMake (`test_voxel_session`) and added to the CI
Linux + ASan jobs.

## T1.4 - The frame-time guard vs the T0.3 baseline

Same host class (llvmpipe software Vulkan), the T0.3 protocol
(`WS_VOXEL_BENCH_MODE=scale`, 23 s, vsync off, fixed seed):

| Metric | T0.3 baseline | After T1.2 |
|---|---|---|
| startup generation | 310.6 ms (1.213 ms/chunk) | 313.0 ms (1.223 ms/chunk) |
| CPU meshing | 881.2 ms (3.442 ms/chunk) | 886.9 ms (3.464 ms/chunk) |
| CPU upload | 46.96 ms / 10,590,144 B | 49.00 ms / 10,590,144 B |
| update p50/p95 (dist 128) | 0.235 / 0.292 ms | 0.254 / 0.327 ms |
| wall p50 (dist 64/128/256) | 33.8 / 66.0 / 65.1 ms | 34.6 / 66.4 / 66.7 ms |
| gpu p50 (dist 128) | 62.7 ms | 62.5 ms |

No regression: all CPU-side columns sit inside the llvmpipe host's
run-to-run noise band (the wall/gpu columns are software-rasterization
bound and unchanged). The scripted phase run (spin/still/move/edit)
also matches the baseline's edit-phase profile (update p50 0.175 ms).

Verification: all eight headless suites green (test_voxel_logic
576,552 assertions, test_voxel_session 17,889, test_rgba_terrain_core
182,400, test_physics 16,801, plus terrain-import/block-defs/mining/
inventory); the GPU frame harness 16/16 pixel pins PASS on software
Vulkan (terrain, horizon, the 10-degree-turn displacement -36 px); the
scripted bench boots and completes with healthy percentiles.

This llvmpipe table is the software half of T1.4. The hardware half
(Windows/MSVC/Radeon dev host, with the measured same-build noise band
the 5 % rule needs) is recorded separately in
`AGENT_TASKS/reports/2026-12-06-voxel-t14-frame-time-guard/REPORT.md`,
which is where T1.4 was ticked in the production plan.

Phase 2 follow-up: T2.1 (`AGENT_TASKS/reports/2026-12-06-voxel-t21-world-lib/REPORT.md`)
moved the chunk storage this decomposition left in `ws::gameplay`
(`ChunkedGrid3D`) into the new `ws::world` lib; `world.hpp:41` now includes
`<ws/world/chunked_grid3d.hpp>`, and `ws::gameplay` keeps a one-release alias
for the old spelling. Nothing in this report's numbers changes.
