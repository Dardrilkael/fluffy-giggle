# T3.5 — corruption quarantine and durable chunk recovery

Date: 2026-12-10
Task: `docs/VOXEL_GAME_PRODUCTION_PLAN.md` Phase 3, T3.5
Status: implementation and verification passed; complete Debug gate green

## Scope and ownership

Implemented opt-in corruption recovery for normal production Play:

- `apps/voxel_game/src/persistence/region_store.hpp`
- `apps/voxel_game/src/persistence/region_store.cpp`
- `apps/voxel_game/src/persistence/saved_chunk_source.hpp`
- `apps/voxel_game/src/persistence/saved_chunk_source.cpp`
- `apps/voxel_game/src/persistence/chunk_saver.hpp`
- `apps/voxel_game/src/persistence/chunk_saver.cpp`
- `apps/voxel_game/src/main.cpp`
- `apps/voxel_game/src/hud.hpp`
- `apps/voxel_game/src/hud.cpp`
- `apps/voxel_game/tests/test_chunk_recovery.cpp`
- `apps/voxel_game/CMakeLists.txt`

Recovery reuses the app-owned VXCH/VXRG codecs, `ws::settings::FileSystem`, the
existing bounded streamer jobs and T3.4's dedicated one-thread disk pool.
`ws::world` remains generic, header-only and core-only. No wire-format field,
third-party public dependency, native app-side filesystem path or binary fixture
was added. All test fixtures are source text and memory.

## Recovery policy

A `SavedChunkSource` without a recovery handler preserves the T3.3 behavior:
corruption, unsupported data and incompatible generator/content versions are
hard errors and are never overwritten. Normal Play configures the handler.

Only `RegionError::not_found` permits unconditional generation. With a handler,
these failures are recoverable:

- `RegionError::truncated`, `bad_magic`, `unsupported_version`, `invalid_header`,
  `invalid_dimensions`, `invalid_directory`, `invalid_chunk` and
  `trailing_bytes`;
- `ChunkSourceError::incompatible_generator` and `incompatible_content`.

`RegionError::io` is never healed. Temporary cleanup, quarantine and activation
failures also propagate rather than being classified as fresh damage. There is
no implicit migration: an incompatible durable record is preserved in quarantine
and a replacement with the active generator/content identity is generated. An
invalid generated identity fails before any quarantine or replacement write.

## Durable commit protocol

The streamer worker validates/loads first and generates an immutable replacement
only after a genuine miss or recoverable damage. Recovery then runs on the same
single disk worker as ordinary saves:

```text
recheck the requested target on the disk worker
-> if a racing recovery installed a compatible chunk, retain it (replaced=false)
-> encode the replacement and validate its identity
-> preserve independently decodable siblings if the old directory is trustworthy
-> build and parse the complete canonical recovered VXRG container
-> write <region>.recover through FileSystem (<region>.recover.tmp internally)
-> choose a fresh .corrupt, .corrupt.1, ... path with at most 1,024 probes
-> atomically rename active region to quarantine
-> atomically rename staging to active
-> on activation failure, attempt to rename quarantine back to active
-> reload the committed requested chunk on the disk worker
-> return that owned durable chunk to the streamer
-> only a successful streamer Result can reach owner-world adoption
```

Untouched valid VXCH records are copied byte-for-byte when their directory is
trustworthy. Other damaged records are omitted for their own later explicit
recovery. A malformed container salvages no records through untrusted offsets;
its exact original bytes still remain in quarantine. Existing quarantine files
are never overwritten.

`RegionRecovery` reports whether replacement occurred, the number of preserved
siblings and the quarantine path. Its path is empty when no replacement was
needed or the active file had disappeared. Staging, stale-staging cleanup,
quarantine, activation and rollback errors are explicit `Result` failures.

Every rename is atomic through the FileSystem seam. The active-to-quarantine and
staging-to-active pair is **not** one transaction: forced-process interruption
between those operations, or during a failed rollback, remains a real-system
acceptance gate. No claim is made that injected fake-filesystem failures prove
power-loss or kill-9 safety.

## Cross-pool ownership and race correction

`ChunkSaveService::recover_corrupt_chunk` submits to its independent
`JobSystem{1}`. The calling streamer job polls that distinct handle with
`std::this_thread::yield()` and then takes its `Result`; it does not call
`JobHandle::wait()` from inside a job, which `ws::jobs` forbids.

The disk worker reloads and returns the durable chunk **before releasing the disk
queue**. `SavedChunkSource::load_or_generate` returns that owned copy directly
with `ChunkOrigin::generated`. It does not perform a second streamer-side region
read. Such a read could race another same-region recovery's quarantine and
activation and transiently observe missing data or a stale checksum.

This owned-result handoff is also why failed commit/reload cannot produce a
partial `ChunkLoad`: there is no mutable owner-world object touched by either
worker. Owner revisions, lifecycle and renderer state remain owner-only.

## Production notification and shutdown

The disk worker retains one mutex-protected `RecoveryNotice`. The first incident
supplies its coordinate, quarantine path and human-readable reason; additional
incidents only increment `recovered_chunks`. Thus memory and UI notices stay
bounded under concurrent damage.

The owner drains the optional record, logs its details and presents one nonfatal
warning panel for eight seconds of `Playing` time. Loading/modal time does not
expire an unseen notice. Recovery does not terminate gameplay.

Production constructs the saver before the recovery-enabled saved source and
captures the saver pointer in its handler. Shutdown clears and joins streamer
work before resetting the saver, so no handler can outlive its disk service.

## Focused coverage

Ten deterministic test cases (plus the aggregate CTest entry) cover:

1. healthy sibling preservation, omission of another damaged record, exact
   quarantine bytes and `.corrupt`/`.corrupt.1` evidence retention;
2. opt-in incompatible-generator, incompatible-content and unknown-region-version
   recovery, no-handler rejection and a compatible racing target returning
   `replaced=false`;
3. read/I/O refusal and invalid generated identities, with no quarantine or
   overwrite;
4. staging-write, stale-staging-cleanup, quarantine-rename, activation-rename,
   successful rollback, failed rollback and the bounded 1,024-path probe;
5. six malformed-directory variants, with no salvage through untrusted offsets;
6. eight truncation lengths, preserving every exact damaged original;
7. 48 bounded bit flips: 16 header/directory mutations and 32 requested-record
   mutations;
8. actual `ChunkStreamer` adoption only after the distinct disk worker commits;
9. failed activation producing neither owner-world adoption nor a recovery
   notice;
10. two synchronized concurrent incidents producing two durable chunks and one
    coalesced notice with `recovered_chunks == 2`.

The fake filesystem supports injected read/write/remove failures, independent
quarantine/activation/rollback rename failures, a two-reader barrier, recovery
thread-ID capture and thread-safe maps/events. Temporary writes are atomically
published in memory. The sweeps are deterministic and capped; they are not an
unbounded fuzzer or real-filesystem interruption test.

## Development failures and corrections

### Preserved-record dangling spans

An early focused run passed only **6/11 entries** (five failures). Symptoms
included healthy records failing with `chunk magic is not VXCH`, intermittent
SIGSEGV and invalid rebuilt offsets/magic.

`recover_chunk` originally declared its previous `RegionBytes` inside the read
scope. `RegionRecords` retained spans into `previous->bytes` after that storage
had been destroyed, then used those spans while assembling the replacement. The
fix retains `std::optional<RegionBytes> previous` until after
`build_region_records` has copied every retained record. This was a real
production lifetime defect found by the new tests.

### Concurrent streamer-side reload race

After the lifetime fix, concurrent incidents could still return `chunk payload
checksum mismatch`. The recovery handler originally returned only `Status`, and
the streamer reread the region after the disk worker returned. Another same-
region recovery could quarantine/replace that file in between.

`RecoveryHandler` and `ChunkSaveService::recover_corrupt_chunk` now return
`Result<Chunk>`. The disk worker commits, reloads and returns the owned durable
chunk before its queue advances; the streamer adopts that result directly.

### Test-only corrections

- An asynchronous test lambda captured its `coord` submit parameter by reference,
  allowing both results to name chunk 1. It now captures `[&, coord]`.
- The concurrent test initially asserted under `world/regions`, while production
  correctly uses `saves/seed-42/regions`. It now uses
  `world_region_root(kIdentity.seed)` for seeding, synchronization and assertions.
- After the lifetime fix, a second damaged record is correctly omitted. Its test
  expectation changed from `invalid_chunk` to `not_found`, matching the documented
  later-explicit-recovery policy.
- Production compilation corrections included `.c_str()` for the HUD string,
  `.has_value()` for `Status` and `ws::core::unexpected<ws::core::Error>` where a
  `Result<ChunkLoad>` returns an error.

### Transient Windows executable locks

One serialized production link reported:

```text
LINK : fatal error LNK1104: cannot open file 'bin\voxel_game.exe'
```

No running `voxel_game` process was identified; retrying the serialized target
build linked successfully. A later serialized test link reported:

```text
LINK : fatal error LNK1104: cannot open file 'bin\test_voxel_saved_source.exe'
```

`Get-Process` showed no `test_voxel_saved_source`,
`test_voxel_chunk_recovery` or `voxel_game` process. Retrying the same serialized
target build linked all three test executables successfully. Neither transient
lock is represented as a source failure or a clean first attempt.

## Focused commands and results

Final serialized build and focused CTest command through the MSVC development
shell:

```powershell
. ./tools/dev-shell.ps1; cmake --build --preset debug --target test_voxel_chunk_recovery test_voxel_saved_source test_voxel_chunk_saver test_voxel_streaming voxel_game -- -j1; if ($?) { ctest --preset debug -R "voxel_(chunk_recovery|saved_source|chunk_saver|streaming)" --output-on-failure }
```

Result: build passed, including the production executable; **38/38 entries
passed**, zero failed, in 3.44 seconds. This comprises:

- streaming: nine cases plus aggregate;
- saved source: six cases plus aggregate;
- chunk saver: nine cases plus aggregate;
- chunk recovery: ten cases plus aggregate.

This is focused verification only, not the complete Debug gate. No concurrent
build was run.

## Complete Debug gate

Complete serialized build command:

```powershell
. ./tools/dev-shell.ps1; cmake --build --preset debug -- -j1
```

Result: passed (exit code 0), including the final `test_voxel_session` and
`test_voxel_region_store` rebuilds after the shared HUD/region changes.

Complete suite command:

```powershell
. ./tools/dev-shell.ps1; ctest --preset debug --output-on-failure
```

Result: **2,525/2,525 entries passed**, zero failed, in 1,043.73 seconds. This
includes `check_deps` (test 1, passed in 30.99 seconds), every voxel entry and
all ten new recovery cases plus their aggregate entry. This is the clean complete
Debug delivery gate; no unrelated source or test was modified to obtain it.

No rendering, terrain or layout benchmark was changed. The behavioral tests above
are not frame-time evidence; Phase 3's one-hour save/frame-spike capture remains
open.

## Documentation and exclusions

Updated:

- `docs/VOXEL_GAME_PRODUCTION_PLAN.md` T3.2–T3.5 and the recovery checkbox;
- `apps/voxel_game/README.md` persistence architecture and known limits;
- `apps/voxel_game/ARCHITECTURE.md` recovery ownership, commit protocol and races;
- `apps/voxel_game/VOXEL_ENGINE_ROADMAP.md` persistence state;
- `apps/CLAUDE.md` app-owned live persistence/recovery boundary;
- `libs/world/FORMAT.md` stable corruption/compatibility boundary.

`apps/voxel_game/textures.rar` and `test_terrain_gen.cpp` are unrelated and remain
untouched and uncommitted. Only explicit T3.5 implementation, test, documentation
and report paths will be staged.

## Open acceptance and follow-ups

- T3.6 owns complete player/world session persistence and migrations. T3.7 owns
  the world manifest and create/list/load/rename/delete UI.
- No real production-process edit → quit → relaunch run was performed. Focused
  save/reload/recovery tests prove the mechanism, not that native workflow.
- No forced-process interruption during a real save or between the two recovery
  renames was performed. Atomic rename does not make the pair transactional.
- No native visual inspection of the recovery HUD was performed.
- No one-hour save-session capture or frame-spike measurement was performed.
  Phase 3 acceptance therefore remains open.
- T2.8's continuously moving ten-minute walk, visual-seam, no-stall,
  bounded-moving-memory and declared-target-GPU gates remain open. The earlier
  120-second Radeon run stopped at a terrain wall after 43.195 blocks, recorded
  18 frames over 50 ms (maximum 118.252 ms), then remained stationary. It is not
  moving, no-stall or target-GPU evidence.

No hardware, long-running interactive, store, legal or device acceptance is
claimed. No network endpoint, telemetry, public relay or store action was used.
