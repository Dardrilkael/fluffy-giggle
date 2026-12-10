# T3.4 — bounded asynchronous saves and recovery ordering

Date: 2026-12-10
Task: `docs/VOXEL_GAME_PRODUCTION_PLAN.md` Phase 3, T3.4
Status: implementation and verification passed; complete Debug gate green

## Scope and ownership

Implemented scheduled, revision-safe block persistence for normal production
Play:

- `apps/voxel_game/src/persistence/chunk_saver.hpp`
- `apps/voxel_game/src/persistence/chunk_saver.cpp`
- `apps/voxel_game/src/persistence/saved_chunk_source.hpp`
- `apps/voxel_game/src/persistence/saved_chunk_source.cpp`
- `apps/voxel_game/src/main.cpp`
- `apps/voxel_game/tests/test_chunk_saver.cpp`
- `apps/voxel_game/CMakeLists.txt`

The app now links `ws::platform` for directory preparation and
`ws::platform::Autosave`. All disk operations continue through
`ws::settings::FileSystem`; serialization uses the existing app-owned VXCH/VXRG
codec and `ws::settings::json`. `ws::world` remains generic, header-only and
core-only. No wire-format field, third-party public dependency, native app-side
filesystem path or binary fixture was added.

## Dedicated worker and bounded owner work

`ChunkSaveService` owns `ws::jobs::JobSystem jobs_{1}`. Disk isolation comes
from this dedicated one-thread pool: `JobOptions::group` is only a
cancellation/wait tag. Every `FileSystem`, directory and `Autosave` call runs
inside a job on that worker. The owner thread only snapshots chunks, submits or
collects jobs, integrates owned results and mutates `World`.

Defaults are:

- autosave interval: 5 seconds; zero disables periodic saves, not explicit
  flushes;
- queued immutable snapshots: at most 8 in one outstanding batch;
- completed outcomes integrated by a normal update: at most 2, independently of
  the snapshot cap.

Both size budgets are clamped to at least one. Further dirty chunks are submitted
in later batches, and completions beyond the integration budget remain queued.
There is one batch job outstanding at a time; recovery cleanup is a separate job
submitted only after all dirty work drains.

`SavedChunkSource::save_snapshot(const Chunk&)` validates world identity and
writes the immutable chunk without touching owner revisions or lifecycle. The
existing synchronous `save_chunk(Chunk&)` remains for focused tests and exact
revision coverage.

## Exact revisions, lifecycle and failures

A snapshot carries the chunk's exact app-owned `edit_revision`. Successful
owner integration calls `complete_chunk_save` only when the completion still
applies to that incarnation and is newer than its durable baseline. A real owner
edit made while the worker is blocked therefore remains `kSave`-dirty after the
older disk snapshot completes. Missing chunks, older incarnations and completions
at or below `saved_revision` are counted stale and cannot clear newer state.

Where legal, admission transitions `kDirty`/`kReadyToUpload` to `kSaving`.
Completion restores `kDirty` if mesh sections remain dirty or active, otherwise
`kResident`. A chunk already meshing keeps that lifecycle; its immutable copy is
safe to encode and `kSave` still prevents eviction. Failed completions re-mark
`kSave` and do not advance `saved_revision`.

The first failure is retained for nonfatal reporting. Normal updates do not
immediately spin against a failed disk: an explicit flush authorizes a retry,
while periodic retry waits for a later autosave interval. `flush(World&)` blocks
for orderly exit, starts work even when initially idle, drains every remaining
batch and returns the first failure instead of retrying forever. Cancellation
and `join` never submit replacement work or falsely acknowledge chunks already
written before cancellation; those chunks conservatively remain dirty.

## Commit and recovery ordering

The paths are rooted at `saves/seed-<seed>/`, with regions under `regions/` and
the session at `session.json`. Each save cycle executes:

```text
ensure world root
-> ensure region root
-> Autosave::snapshot(session bytes): recovery content, then marker
-> atomically save every immutable chunk snapshot in the batch
-> atomically write session.json only if every chunk in that batch committed
-> owner integrates exact-revision outcomes
-> after all dirty work drains, Autosave::finish(): marker, then content removal
```

A partial region batch never advances the session commit. Successful individual
chunks may still be acknowledged. Failed writes preserve the old region/session
bytes and unsaved revisions. A session-only retry writes no clean region.
Failed or cancelled work does not call recovery cleanup. Cleanup failure is
reported; marker-removal failure leaves the recoverable pair, while content-
removal failure after marker removal leaves only an unclaimed orphan.

The minimal version-1 session document currently contains only:

```json
{
  "version": 1,
  "seed": 42,
  "generator_version": 2,
  "content_version": 1
}
```

The seed value is illustrative; production uses the active `WorldIdentity`.
Player pose, inventory/tool wear, health, game time, settings overrides, world
metadata and full session migrations remain T3.6/T3.7.

## Production wiring

Normal production Play constructs the saver from the active world identity.
Legacy/import generation-only modes retain their previous behavior. The saver
updates after gameplay/state dispatch so the current frame's edits are included.
Entering `Paused` requests a nonblocking full drain. Errors are logged without
terminating gameplay.

Orderly destruction first disables streamer admission and clears/joins its jobs,
then performs the blocking save flush. This prevents generation or eviction from
racing the final owner-thread drain. The saver is explicitly reset before the
streamer, renderer, shared pool and filesystem seams are destroyed.

## Focused coverage

Nine deterministic test cases use an in-memory filesystem, a controllable first
region-write gate and a deterministic recovery clock. They cover:

1. one disk worker and complete directory/content/marker/region/session/cleanup
   ordering;
2. a real owner edit during blocked disk I/O: durable bytes stay at the old
   snapshot, the newer in-memory revision remains dirty, and a second flush
   persists it;
3. stale success cannot acknowledge a newer durable baseline;
4. snapshot admission and completion integration budgets are independent and
   carry remaining work;
5. failed region writes preserve old region/session bytes and dirty revisions;
   ordinary updates do not tightly retry when periodic saves are disabled;
6. session-write failure retries the session without rewriting clean regions;
7. directory, recovery-content, marker, marker-removal and content-removal
   failures preserve their specified ordering and recovery state;
8. autosave interval, nonblocking pause request and clean orderly-exit session
   commit;
9. cancellation/join leaves unsaved revisions dirty and recovery data present.

All fixtures are source text and memory. No real save files or binary fixtures
are created by this suite.

## Development failures and corrections

- The initial out-of-class `run_batch` definition used the private nested
  `BatchResult` without qualification. Its return type is now
  `ws::core::Result<ChunkSaveService::BatchResult>`.
- Initial test compilation fixed `Chunk` scope and gave the directory lambda an
  explicit `ws::core::Status` return type.
- The direct executable is `build/debug/bin/test_voxel_chunk_saver.exe`; an
  initial probe used a nonexistent `build/fc-msvc-debug` path.
- An idle `flush()` initially returned success without starting a save cycle.
  It now requests and starts a cycle before its drain loop. Tests exposed this
  through missing writes and an injected directory failure that had not run.
- A lifecycle expectation was corrected to `kDirty`: saving a freshly edited
  chunk does not erase its outstanding mesh work.
- Failure injection and event assertions target the exact
  `write:saves/seed-42/session.json` operation so recovery-content paths cannot
  be mistaken for the session path.
- Write-gate atomics moved into the longer-lived test harness. The owner no
  longer resets a callback that the worker could concurrently inspect or invoke.

## Focused commands and results

Serialized build through the MSVC development shell:

```powershell
. ./tools/dev-shell.ps1; cmake --build --preset debug --target test_voxel_chunk_saver voxel_game -- -j1
```

Result: passed (exit code 0), including the production game.

Direct focused suite:

```powershell
& ./build/debug/bin/test_voxel_chunk_saver.exe
```

Result: **9/9 test cases and 155/155 assertions passed**, zero failed.

Focused CTest:

```powershell
. ./tools/dev-shell.ps1; ctest --preset debug -R voxel_chunk_saver --output-on-failure
```

Result: **10/10 entries passed**, zero failed, in 2.49 seconds. These are the
nine discovered cases plus the aggregate suite entry.

Shared saved-first/streaming regression build and run:

```powershell
. ./tools/dev-shell.ps1; cmake --build --preset debug --target test_voxel_saved_source test_voxel_streaming voxel_game -- -j1
. ./tools/dev-shell.ps1; ctest --preset debug -R "voxel_(chunk_saver|saved_source|streaming)" --output-on-failure
```

Result: build passed; **27/27 entries passed**, zero failed, in 3.37 seconds.
No concurrent build was run.

## Complete Debug gate

Complete serialized build:

```powershell
. ./tools/dev-shell.ps1; cmake --build --preset debug -- -j1
```

Result: passed (exit code 0).

Complete suite command:

```powershell
. ./tools/dev-shell.ps1; ctest --preset debug --output-on-failure
```

Result: **2,514/2,514 entries passed**, zero failed, in 1,003.64 seconds on
the fourth complete run. This includes `check_deps` and every voxel entry. The
three preceding complete runs and their isolated diagnostic reruns are recorded
below; none is represented as green.

The first complete run finished with **2,513/2,514 entries passed** in 1,795.08
seconds. All voxel entries, including the ten new saver entries, and
`check_deps` passed. The sole failure was the unrelated
`ai_gen_trainer_smoke` (test 2174): its real interrupt/resume check expected
`completed_epochs: 2` but printed `completed_epochs: 11`.

Isolated diagnostic rerun:

```powershell
. ./tools/dev-shell.ps1; ctest --preset debug -R '^ai_gen_trainer_smoke$' --output-on-failure
```

Result: **1/1 passed** in 4.44 seconds. No AI trainer source or test was changed.
The second complete run finished with **2,513/2,514 entries passed** in
1,396.86 seconds. All voxel entries, including the ten new saver entries, and
`check_deps` again passed. Its sole failure was the unrelated aggregate `jobs`
test (test 257): the shutdown submit-racing-teardown case expected
`JobState::cancelled` (4) but observed `running` (5). The separately discovered
entry for that same case passed in the complete run.

Isolated diagnostic rerun:

```powershell
. ./tools/dev-shell.ps1; ctest --preset debug -R '^jobs$' --output-on-failure
```

Result: **1/1 passed** in 0.73 seconds. No jobs source or test was changed.

The third complete run finished with **2,513/2,514 entries passed** in
1,443.42 seconds. All voxel entries and `check_deps` again passed. Its sole
failure was the unrelated aggregate `physics` test (test 1398): the Jolt
steady-state allocation check observed four allocations where its separately
discovered entry in the same run observed zero and passed.

Isolated diagnostic rerun:

```powershell
. ./tools/dev-shell.ps1; ctest --preset debug -R '^physics$' --output-on-failure
```

Result: **1/1 passed** in 18.11 seconds. No physics source or test was changed.

The fourth complete run then passed **2,514/2,514 entries**, zero failed, in
1,003.64 seconds. This is the single clean complete-suite delivery gate. The
three earlier failures were in three different unrelated
timing/runtime-sensitive aggregate tests, while every T3.4 and other voxel
entry passed in every complete run. No unrelated source or test was modified to
obtain the clean run.

No rendering, terrain or layout benchmark was changed. The behavioral tests
above are not frame-time evidence; the phase's one-hour save/frame-spike capture
remains open.

## Documentation and exclusions

Updated:

- `docs/VOXEL_GAME_PRODUCTION_PLAN.md` current persistence gap and T3.2–T3.4;
- `apps/voxel_game/README.md` architecture and known limits;
- `apps/voxel_game/ARCHITECTURE.md` T3.4 ownership, budgets and commit order;
- `apps/voxel_game/VOXEL_ENGINE_ROADMAP.md` persistence state;
- `apps/CLAUDE.md` app-owned live persistence boundary;
- `libs/world/FORMAT.md` live asynchronous-writer boundary.

`apps/voxel_game/textures.rar` and `test_terrain_gen.cpp` are unrelated and remain
untouched and uncommitted. Only explicit T3.4 implementation, test,
documentation and report paths will be staged.

## Open acceptance and follow-ups

- T3.5 owns live corruption quarantine/regeneration, one nonfatal UI notification
  and bounded truncation/bit-flip/malformed-directory fuzz sweeps. Current
  corrupt or incompatible saves remain errors; they are not silently healed.
- T3.6 owns complete player/world session persistence and migrations. T3.7 owns
  the world manifest and create/list/load/rename/delete UI.
- No real production-process edit → quit → relaunch run was performed. Focused
  save/reload tests prove the persistence mechanism, not that native workflow.
- No forced-process interruption during a real save or one-hour save-session
  capture was performed. Injected filesystem failures are not kill-9, power-loss
  or frame-spike evidence. Phase 3 acceptance therefore remains open.
- T2.8's continuously moving ten-minute walk, visual-seam, no-stall,
  bounded-moving-memory and declared-target-GPU gates remain open. The earlier
  120-second Radeon run stopped at a terrain wall after 43.195 blocks, recorded
  18 frames over 50 ms (maximum 118.252 ms), then remained stationary. It is not
  moving, no-stall or target-GPU evidence.

No hardware, long-running interactive, store, legal or device acceptance is
claimed. No network endpoint, telemetry, public relay or store action was used.
