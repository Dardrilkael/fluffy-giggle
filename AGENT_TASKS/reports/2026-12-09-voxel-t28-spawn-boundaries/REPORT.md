# T2.8 — safe spawn, finite boundaries and walking regression capture

Date: 2026-12-09

Status: the implementation and focused correctness coverage pass. A complete 120-second Release regression capture exists, but the plan's continuously moving ten-minute, no-stall, bounded-moving-memory, visual-seam and declared-target-GPU acceptance remains open. T2.8 is therefore intentionally not checked complete in the production plan.

## Scope and ownership

All new production-spawn and walking-capture code is app-private. No public ws API or third-party dependency changed.

- `production_spawn.*` searches final generated chunks without materializing a resident `World`. It returns `ws::core::Result<ProductionSpawn>` and honors cooperative cancellation.
- `WorldLoader` prepares the sampler, pre-warms hydrology and selects the spawn on its existing background future. The owner thread starts streaming only after that preparation succeeds.
- Normal Play retains origin `(0,0)`; the walking capture uses an app-private origin near the finite plan's south edge.
- `World` owns finite horizontal bounds and distinct movement/interaction occupancy queries. The renderer owns GPU resources and the asynchronous mesher; the spawn search and generation workers do not access either.
- `walk_bench.hpp` owns scripted forward/jump input and measurements. It observes owner-thread world/session/renderer statistics only.
- `capture_walk.ps1` samples process memory externally, so app code did not acquire Windows SDK includes.

The deterministic world seed now initializes to `0xC0FFEE` (`12648430`) at the loader's definition rather than leaving initialization to constructor call sites.

## Spawn selection

The search generates chunks in deterministic Chebyshev rings around the requested origin. Within each chunk it orders candidates by squared distance from the origin, then Z, then X.

A valid column must have:

1. open sky down to the first occupied cell, so a dry cave floor is not accepted as an outdoor spawn;
2. non-water, collision-supporting ground;
3. three collision-supporting cells including the ground and the two below it;
4. two empty player-body cells;
5. clearance from accepted decoration/structure footprints, with one additional cell for player width.

The spawn probe uses the same final six-pass `ProductionTerrainGenerator` as streaming. It does not invent a second height/climate/spawn model.

Entry waits for the real 3×3 chunk neighborhood around the selected spawn. Finite-plan clipping makes the requirement nine chunks in the interior, six at an edge and four at a corner. Loading progress reports resident, requested/in-flight and failed work rather than displaying a fixed timer. `Session::spawn_at` verifies residency, support and both body cells before placing the controller.

## Movement and interaction boundaries

The production plan is explicit: game X/Z are signed `[-2048,2047]`, chunk coordinates are `-128..127`, generator version is 2 and content version is 1.

Movement deliberately differs from interaction:

- below-world, out-of-plan and not-yet-resident cells are collision-solid;
- above-world cells are open;
- unloaded cells remain non-targetable by the interaction raycast;
- `World::block_at` retains its existing air result for unloaded data reads.

A one-chunk grid halo keeps local collision queries inside `VoxelGrid3D`'s descriptor. This prevents movement into missing terrain without creating an invisible minable wall.

## Walking protocol

`WS_VOXEL_BENCH_MODE=walk` is separate from the existing `scale` benchmark and the legacy scripted compatibility benchmark.

The walk:

- starts from sampler-selected production spawn near Z=2047 and requests negative-Z travel;
- injects only forward and held jump, with no yaw, strafe, backward or sprint;
- advances elapsed duration only on actual Playing frames;
- uses unclamped wall-clock time, not physics-clamped delta time;
- excludes a three-second warm-up;
- retains every measured wall/update/GPU sample and computes exact nearest-rank p50/p95/p99;
- counts wall frames over 50 ms;
- records one-second residency, generation, meshing, upload and position observations;
- samples process working set/private bytes externally approximately once per second.

The C++ driver retains the plan's 600-second default. At the user's request, the local PowerShell regression script defaults to **120 seconds**, with a 300-second process timeout. This shorter run does not replace the production plan's ten-minute continuous-walking acceptance gate.

## Focused correctness coverage

`test_production_spawn.cpp` adds six test cases covering deterministic sampler-only spawn, all four plan corners, clipped neighborhoods, cancellation/retry, unloaded collision versus interaction visibility, and invalid-spawn readiness. Its earlier direct run passed **73 assertions**.

`test_walk_bench.cpp` adds four test cases covering forward/jump-only input, real wall time versus clamped physics time, warm-up exclusion, queue/hitch observations, exact all-frame percentiles, sparse GPU samples, invalid elapsed samples and retained travel accounting. Its direct run passed **36 assertions**.

The existing world-directory suite also covers collision-solid unloaded cells and the separate non-targetable interaction policy.

Commands:

```bash
powershell.exe -NoProfile -ExecutionPolicy Bypass -Command ". ./tools/dev-shell.ps1; cmake --build --preset debug --target test_voxel_logic test_voxel_production_spawn test_voxel_walk_bench -- -j1"
powershell.exe -NoProfile -ExecutionPolicy Bypass -Command ". ./tools/dev-shell.ps1; ctest --preset debug -R 'voxel_(logic|production_spawn|walk_bench)$' --output-on-failure"
```

Result:

```text
Test #2122: voxel_logic .............. Passed 32.19 sec
Test #2128: voxel_production_spawn ... Passed 36.61 sec
Test #2129: voxel_walk_bench ......... Passed 0.03 sec

100% tests passed, 0 tests failed out of 3
Total Test time (real) = 73.58 sec
```

The complete Debug workspace build was then run serially because earlier parallel executable links intermittently failed to open output files:

```bash
powershell.exe -NoProfile -ExecutionPolicy Bypass -Command ". ./tools/dev-shell.ps1; cmake --build --preset debug -- -j1"
```

It succeeded. `git diff --check` also passed; Git emitted only LF-to-CRLF conversion warnings.

## Completed 120-second Release capture

Command:

```bash
powershell.exe -NoProfile -ExecutionPolicy Bypass -File ./apps/voxel_game/benchmarks/capture_walk.ps1 -Seconds 120 -TimeoutSeconds 300 -OutputDirectory benchmark-results/walk
```

Artifacts (local generated evidence, not committed):

- `benchmark-results/walk/20261209-164514/walk.log`
- `benchmark-results/walk/20261209-164514/walk.stderr.log`
- `benchmark-results/walk/20261209-164514/memory.csv`

The capture command completed with exit code 0. PowerShell 5.1 did not expose `$process.ExitCode` for the child, so script success also requires the app's `walk:summary`; stderr contains `main_loop returned 0`.

Configuration:

- GPU: **AMD Radeon R7 200 Series**, available regression hardware only;
- four job workers;
- seed `12648430` (`0xC0FFEE`);
- spawn origin Z `2047`; selected spawn `(0,13,2046)`;
- one-time hydrology pre-warm `27871.16 ms`;
- requested window 1920×1080; actual framebuffer 1920×1061;
- immediate present/vsync off;
- render distance `260.0`;
- walking elapsed `120.003 s`; measured after warm-up `117.003 s`;
- `26,742` measured frames.

Exact summary:

```text
walk:summary,elapsed_s=120.003,measured_s=117.003,frames=26742,travelled_xz=43.195,delta_x=0.000,delta_z=-43.195,wall_p50_ms=3.416,wall_p95_ms=8.369,wall_p99_ms=19.596,wall_max_ms=118.252,wall_over_50_ms=18,update_p50_ms=1.727,update_p95_ms=4.526,update_p99_ms=9.796,gpu_n=26742,gpu_p50_ms=2.195,gpu_p95_ms=2.638,gpu_p99_ms=2.761,resident=627,gen_in_flight=0,mesh_queued=0,mesh_completed=0,gen_requests=627,gen_completions=627,gen_failures=0,gen_discards=0,unloads=0
```

Frame statistics:

| Measurement | p50 | p95 | p99 | Maximum / count |
|---|---:|---:|---:|---:|
| Wall frame, ms | 3.416 | 8.369 | 19.596 | 118.252 ms |
| Update CPU, ms | 1.727 | 4.526 | 9.796 | not separately summarized |
| GPU frame, ms | 2.195 | 2.638 | 2.761 | 26,742 samples |

Eighteen measured wall frames exceeded 50 ms. Therefore the no-load-stall/no-hitch acceptance is not met even for this regression path. The low stationary-tail percentiles must not be relabeled as continuous moving-streaming performance.

### The wall stop is material to interpretation

The player moved `43.195` blocks along negative Z and then remained at Z=`2003.300`. The first stationary one-second report is walking second 10. The player was colliding with terrain; holding forward/jump did not produce continued travel. Reduced generation/upload work after the stop also explains the subsequent frame-rate improvement.

Final streaming state:

- resident chunks `627`;
- requests/completions/failures/discards/unloads `627/627/0/0/0`;
- maximum observed generation in flight `16`;
- maximum mesh queue depth `26`;
- maximum completed mesh-result depth `3`;
- final generation and mesh queues empty;
- final tracked meshes `1,254` and GPU section-material meshes `3,353`;
- reported upload bytes became zero from walking second 14 onward.

The sum of post-warm-up per-second upload observations is `19,784,168` bytes. This excludes warm-up and is not a claim about lifetime process traffic.

This is **not** a continuous two-minute traverse and supplies no evidence for continuously bounded streaming memory or stable frame times while entering new terrain.

### Process memory

There are 148 samples across the whole capture, including startup/pre-warm:

| Measurement | Working set | Private bytes |
|---|---:|---:|
| Whole-capture maximum | 271,945,728 | 414,310,400 |
| Final | 271,941,632 | 414,081,024 |

For the stationary interval beginning at capture second 42:

- 106 samples;
- working-set range `271,704,064..271,945,728` bytes;
- private-byte range `414,081,024..414,310,400` bytes;
- end minus start working set `+237,568` bytes;
- end minus start private bytes `-229,376` bytes.

This is a stationary plateau, not proof of bounded memory while continuously entering new terrain.

### Earlier incomplete attempt

The first attempted ten-minute run wrote partial artifacts under `benchmark-results/walk/20261209-151702/` but produced no `walk:summary`, so its script failed. It reached about 237 walking seconds and 259.577 capture seconds and had also been stationary against terrain since about walking second 9. No `walk:error`, generation failure or application crash message was present; an Application Event Log query found no matching event. The termination cause was not established.

A second ten-minute retry was stopped when the user requested a two-minute run. No completed ten-minute capture is claimed.

## Complete Debug gate

First complete run:

```bash
powershell.exe -NoProfile -ExecutionPolicy Bypass -Command ". ./tools/dev-shell.ps1; ctest --preset debug --output-on-failure"
```

Result: **2472/2473 passed; 1 failed**, in **1153.27 seconds**. `check_deps` passed in **8.62 seconds**. All voxel tests passed. The unrelated `ai_gen_trainer_smoke` failed because its real-interrupt resume check expected `completed_epochs: 2` but observed `completed_epochs: 3` and `status: completed`.

Isolated diagnostic rerun:

```bash
powershell.exe -NoProfile -ExecutionPolicy Bypass -Command ". ./tools/dev-shell.ps1; ctest --preset debug -R '^ai_gen_trainer_smoke$' --output-on-failure"
```

Result: **1/1 passed**, in **3.74 seconds**. No AI trainer source or test was changed. A fresh complete suite was required for the delivery gate rather than treating the isolated pass as a green full run.

Final complete repeat (same command): **2473/2473 passed; 0 failed; 0 skipped**, in **994.49 seconds**. `check_deps` passed in **1.70 seconds**. This green complete run, rather than the isolated smoke rerun, is the delivery gate.

## Documentation and exclusions

Updated the production-plan T2.8 entry, `apps/CLAUDE.md`, voxel README, architecture and roadmap. T2.8 remains explicitly unchecked because its acceptance evidence is incomplete.

No benchmark-result artifacts, generated packages, binary fixtures, archives or unrelated scratch files are to be committed. `apps/voxel_game/textures.rar` and `test_terrain_gen.cpp` remain untouched and excluded. No public telemetry, public relay, store or release action was performed.

## Open acceptance and follow-ups

- Exercise a continuously moving route rather than the terrain-stopped tail; retain the wall collision as a real observed result, not a successful walking claim.
- Run the separate ten-minute continuous-walking acceptance when appropriate; the user's requested two-minute run is regression evidence only.
- Investigate and remove the 18 measured >50 ms hitches; no no-stall claim is made.
- Inspect actual visual seams interactively; headless seam equality and this capture do not prove visual acceptance.
- Establish bounded memory while moving into new chunks, not only after residency/uploads settle.
- Repeat performance acceptance on the declared target GPU. The Radeon R7 200 is not that machine.
- Preserve the complete-suite history above, including the transient unrelated smoke failure and the final repeat result.
