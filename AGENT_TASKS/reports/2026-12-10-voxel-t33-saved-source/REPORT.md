# T3.3 — saved-first, save-only-edited streaming

Date: 2026-12-10
Task: `docs/VOXEL_GAME_PRODUCTION_PLAN.md` Phase 3, T3.3
Status: implementation, focused verification and complete Debug gate passed; ready for delivery

## Scope and ownership

Implemented saved-first chunk acquisition and revision-safe, edited-only saving
in the voxel app:

- `apps/voxel_game/src/chunk_source.hpp`
- `apps/voxel_game/src/persistence/saved_chunk_source.hpp`
- `apps/voxel_game/src/persistence/saved_chunk_source.cpp`
- `apps/voxel_game/src/chunk_streamer.hpp`
- `apps/voxel_game/src/chunk_streamer.cpp`
- `apps/voxel_game/src/world.hpp`
- `apps/voxel_game/src/world.cpp`
- `apps/voxel_game/src/main.cpp`
- `apps/voxel_game/tests/test_saved_chunk_source.cpp`
- `apps/voxel_game/CMakeLists.txt`

`ws::world` remains generic, header-only and core-only. The wire format did not
change. All disk operations continue through `ws::settings::FileSystem`; no new
third-party dependency, native app-side filesystem path or binary fixture was
added.

Normal production Play now reads compatible existing regions before generating.
The selected seed chooses `saves/seed-<seed>/regions`, relative to the process
working directory. Legacy generation-only streaming and benchmarks retain their
existing API through `reset_generator`.

This task deliberately does **not** schedule automatic writes. The synchronous
`SavedChunkSource::save_chunk` primitive is covered by focused tests and is the
operation T3.4's future disk worker will use. Immutable owner-thread snapshots,
a dedicated single-writer job group, independently bounded queues, save-root
creation, autosave/pause/exit and recovery-marker ordering remain T3.4. Editing
and quitting therefore still loses new edits.

## Saved-first streaming

`ChunkLoad` carries an owned `Chunk` plus `ChunkOrigin::{saved,generated}`.
`ChunkStreamer::reset_source` installs that origin-aware acquisition callback;
the old generator constructor and `reset_generator` wrap generation in the same
result shape. Existing request admission, priorities, cancellation, bounded
integration, eviction and late-result protection are unchanged.

Saved reads execute inside the existing streamer jobs, not in the frame loop.
Only `RegionError::not_found` in category `voxel.region` permits generation.
Corruption, truncation, unsupported data, generator/content incompatibility and
I/O failure propagate as errors and never silently regenerate or overwrite saved
bytes. Late results still cannot replace a chunk already loaded or edited by
another owner.

Adoption preserves the loaded/generated cells, marks mesh work and does not add
save work. `Stats::saved_loads` and `Stats::generated_chunks` record the two
origins. A source reset cancels and joins old work before replacing the callback;
the app's persistence seam outlives the streamer and its jobs.

## World identity and migration policy

`WorldIdentity` carries the seed and generator/content versions. The seed picks
the per-world region root; both versions are validated against every loaded or
saved VXCH record. Current production identity is generator 2/content 1.

A version mismatch returns an explicit `voxel.source` error. No implicit
migration exists, and no previous production persistence release currently
requires migration. A future supported migration must be explicit. There is not
yet a separate world manifest or session identity document; T3.6/T3.7 own those.

## Exact edit/save revisions

`ws::world::ChunkState::mark_dirty` advances its generic revision only when a new
dirty flag appears. Repeated edits while `kSave` is already set can therefore
leave that revision unchanged. It is suitable for coalescing jobs, not for
acknowledging a particular durable snapshot.

The app now owns two nonserialized counters on `voxel::Chunk`:

```cpp
std::uint64_t edit_revision = 0;
std::uint64_t saved_revision = 0;
```

Every actual `World::set_block` cell change increments `edit_revision`, including
an edit made while `kSave` is already dirty. No-op edits and writes to unloaded
chunks do not. Generation and saved-codec adoption leave both counters at zero
and save-clean; a freshly loaded clean chunk establishes a new in-memory
baseline.

Saving first validates identity and then skips save-clean chunks. For a dirty
chunk it snapshots `edit_revision`, performs the durable region update and calls
`complete_chunk_save(snapshot_revision)` only after success. Completion advances
`saved_revision` monotonically and clears `kSave` only if `edit_revision` still
equals the snapshot. A newer edit or failed write leaves the chunk unsaved, and
the existing streamer eviction guard continues to retain `kSave`-dirty/saving
chunks outside the keep band.

The focused edit-during-write callback intentionally mutates the test chunk
inside the synchronous fake filesystem call. It proves revision arithmetic; it
is not the production threading model. T3.4 will pass immutable snapshots to a
single disk worker so encoding cannot race owner-thread edits.

## Focused coverage

Six source/streaming cases plus the existing nine streaming cases cover:

1. save-clean/generated chunks do not write; every real edit advances the app
   revision even when the generic dirty revision coalesces; repeated saves and
   reload preserve the latest block;
2. an edit during a durable write leaves `kSave` set, records only the older
   snapshot revision and preserves the newer in-memory cell until a second save;
3. a saved hit wins without calling the generator, a genuine miss generates once,
   and generated output consumes no disk;
4. generator/content incompatibility, corrupt data and read I/O failure never
   invoke generation or overwrite bytes;
5. failed writes preserve `edit_revision`, `saved_revision` and `kSave`, a later
   retry succeeds, and the per-seed root spelling is pinned;
6. saved/generated source adoption is counted separately and both actual source
   kinds integrate save-clean while owing mesh work;
7. the pre-existing streamer suite continues to cover negative focus,
   nearest-first admission, bounded integration/eviction, cancellation/retry,
   unsaved/saving retention and late-result rejection.

All fixtures are text/in-memory C++ data. The fake filesystem supports atomic
write-plus-rename behavior and read/write failure injection.

## Development failures and corrections

The first focused build omitted the include-carrying `ws::gameplay` dependency
from the new test target. `world.cpp` failed with:

```text
fatal error C1083: Cannot open include file:
'ws/gameplay/tool_capabilities.hpp': No such file or directory
```

`ws::gameplay` was added to `DEPENDS`, matching comparable voxel test targets.

The first game build then failed in `main.cpp` with `C2664`: the concrete
`ProductionTerrainGenerator` could not implicitly convert to the
`const ChunkGenerator&` (`std::function`) parameter. An explicit compatible
lambda now calls `generator.generate(requested, token)`.

The first direct source run passed 4/5 cases and 63/64 assertions. The failed
case expected an incompatible but save-clean chunk to be rejected. The initial
implementation returned early for save-clean chunks before identity validation.
Validation was moved ahead of the no-write return; no file had been written in
either ordering. The then-current suite subsequently passed 5/5 cases, 74/74
assertions and 16/16 focused CTest entries. A sixth failed-write/retry case and
generated-origin assertions were added afterward and are included in the final
results below.

## Focused commands and final results

Serialized focused build through the MSVC development shell:

```powershell
. ./tools/dev-shell.ps1; cmake --build --preset debug --target test_voxel_saved_source test_voxel_streaming voxel_game -- -j1
```

Result: passed (exit code 0), including the final test additions. No concurrent
build was run.

Direct source suite:

```powershell
& ./build/debug/bin/test_voxel_saved_source.exe
```

Result: **6/6 test cases and 89/89 assertions passed**.

Focused CTest:

```powershell
. ./tools/dev-shell.ps1; ctest --preset debug --output-on-failure -R 'voxel_(saved_source|streaming)'
```

Result: **17/17 CTest entries passed**, zero failed, in 2.12 seconds. These are
15 discovered test cases plus the two aggregate suite entries.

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

Result: **2,504/2,504 tests passed**, zero failed, in 1,165.52 seconds.
`check_deps` passed in 5.07 seconds as test 1. The complete suite exited with
code 0 and no CTest entry was skipped. No test output or source was changed to
obtain this result.

## Documentation and exclusions

Updated:

- `docs/VOXEL_GAME_PRODUCTION_PLAN.md` T3.3 entry;
- `apps/voxel_game/README.md` source map and known limits;
- `apps/voxel_game/ARCHITECTURE.md` saved-first/revision architecture;
- `apps/voxel_game/VOXEL_ENGINE_ROADMAP.md` persistence state;
- `apps/CLAUDE.md` app-owned persistence and live-play boundary;
- `libs/world/FORMAT.md` live reads and compatibility policy.

`apps/voxel_game/textures.rar` and `test_terrain_gen.cpp` are unrelated and remain
untouched and uncommitted. Only explicit T3.3 implementation, test,
documentation and report paths will be staged.

## Open acceptance and follow-ups

- T3.4 owns immutable snapshots, a dedicated single-thread disk worker,
  independently bounded pending/completed queues, save-directory creation,
  autosave interval, pause/orderly-exit flush and `ws::platform::Autosave`
  recovery-marker ordering. Failure must retain old saves and dirty revisions.
- T3.5 owns live corruption quarantine/regeneration and bounded fuzzing. Current
  incompatible/corrupt source failures retain the streamer's existing retryable
  failure behavior; they do not silently heal data.
- T3.6/T3.7 own player/session persistence and world management. No world
  manifest exists yet.
- No real interactive edit → quit → relaunch acceptance was performed. Normal
  Play still does not automatically save, so that workflow loses new edits.
- Phase 3 interrupted-process save and one-hour no-frame-spike acceptance remain
  open. Fake write failures are not kill-9/power-loss evidence.
- T2.8's continuously moving ten-minute walk, visual-seam, no-stall,
  bounded-moving-memory and declared-target-GPU gates remain open. The earlier
  120-second Radeon run stopped at a terrain wall after 43.195 blocks, recorded
  18 frames over 50 ms and is not moving/no-stall/target-GPU evidence.

No hardware, long-running interactive, store, legal or device acceptance is
claimed.
