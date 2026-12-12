# T3.7 — stable world management

Date: 2026-12-12
Task: `docs/VOXEL_GAME_PRODUCTION_PLAN.md` Phase 3, T3.7
Status: implementation and complete Debug verification passed; external acceptance remains open

## Scope and ownership

Implemented manifest-backed world creation, listing, loading, renaming, deletion
and legacy-save import in the title screen:

- `persistence/world_manifest.{hpp,cpp}`: stable world identity, validated
  catalog codec, atomic mutations and conservative recorded-file deletion.
- `persistence/world_browser.{hpp,cpp}`: serialized catalog/dialog jobs and owned
  world-list snapshots adopted by the owner thread.
- `persistence/world_identity.hpp` and `world_paths.hpp`: lightweight identity
  and legacy-location contracts shared without gameplay/physics dependencies.
- `persistence/chunk_saver.{hpp,cpp}`: managed world roots and manifest inventory
  updates ordered before save/recovery writes.
- `menus.*`, `screens.*`, `main.cpp`: stable-ID selection, five-row pagination,
  Unicode name entry, create/import/rename/delete, last-played ordering and Play
  sequencing. Optional PNG previews remain a separate overlay.
- Fake-filesystem, scripted-dialog, saver/recovery and engine-free menu tests.

All disk verbs remain behind `ws::settings::FileSystem`; no directory enumeration,
recursive deletion, app-side native file API or third-party public dependency was
added. No binary fixture or generated archive is part of the change.

## Catalog and path contract

`saves/worlds.json` version 1 records each world's positive signed-64-bit ID,
name, relative path, seed, generator/content versions, creation/last-played Unix
timestamps and known files. Unknown root and per-entry fields survive subsequent
writes. A missing manifest is an empty catalog; malformed/newer data preserves
both the original bytes and the previously loaded visible list.

Managed paths use `worlds/<16-digit-id>`, independently of the display name.
Names are trimmed, nonempty, at most 64 UTF-8 bytes, control-character-free and
unique under ASCII case folding; Unicode case folding is not claimed. Duplicate
IDs, names and paths are rejected. Paths must be nonempty slash-separated
relative paths without backslashes, drive colons, empty segments, `.` or `..`.
Entries sort by last-played descending and then ID ascending.

Rename changes only metadata. `mark_played` cannot move a timestamp backwards.
Legacy import indexes `seed-<seed>` beneath the save root without moving or
rewriting its contents. The old `saves/seed-<seed>` helpers remain for import,
compatibility callers and deterministic benchmarks.

Delete never derives targets from a name or seed, enumerates directories or
recursively removes a directory. It calls `FileSystem::remove` only for the
selected entry's recorded paths. Missing files are harmless; failed removal
leaves the entry present for inspection/retry. Unrecorded legacy files, siblings
and unrelated save-root files are preserved. If the manifest write fails after
partial deletion, the durable old entry remains as a stale inventory rather than
silently losing the index. Multi-file deletion is therefore deliberately not
transactional.

## Worker and save ordering

`WorldBrowser` owns a separate one-thread `ws::jobs::JobSystem`. Native delete
confirmation blocks only that worker. Completed operations return owned vectors;
`poll()` adopts one snapshot on the owner. Busy requests and selection changes
are rejected, cancellation/unavailable confirmation preserves the world, and the
Android unavailable-dialog implementation is covered by a refusal test.

Play first completes `mark_played`, then constructs `ChunkSaveService`, so the
browser and saver cannot concurrently write `worlds.json`. The saver reloads,
merges and atomically saves the manifest on its own disk worker. Missing/corrupt
manifests and unknown IDs are hard errors; it never invents a replacement index
around an existing world.

Before recovery or region/session writes, the saver records prospective session,
recovery, region and fixed-temp destinations. No-new-path updates skip the write.
Successful quarantine then adds its `.corrupt` path. Failed inventory updates
prevent the subsequent save batch and retain dirty state. This narrows the
unrecorded-file window without widening FileSystem; unrecorded files remain
protected rather than becoming deletion candidates.

## Focused coverage and corrections

Coverage includes:

1. exact manifest round trips and unknown-field retention;
2. invalid/duplicate names, IDs and paths, including a late review fix that
   rejects importing the same legacy directory under another name;
3. malformed/newer catalogs and transactional create/rename/mark-played failures;
4. deterministic ordering and monotonic last-played updates;
5. missing files, failed delete/retry and preservation of unrecorded/unrelated
   files;
6. create/import/rename/delete through owned browser snapshots;
7. delete cancellation and unavailable native confirmation;
8. busy/failure behavior preserving visible and durable state;
9. stable-ID row selection, pagination, disabled/busy actions and preview/list
   hit-test isolation;
10. managed save roots, manifest-before-data ordering, injected inventory failure,
    v1 session migration and quarantine inventory recording.

Development corrections included extracting `world_paths.hpp` instead of adding
world/physics/math dependencies to metadata tests, fixing legacy import to store
`seed-<seed>` rather than composing `saves/saves/seed-<seed>`, separating
selection from `mark_played`, matching the JSON writer's actual spacing in tests,
and forcing a genuinely new region path in the inventory-failure test.

Final focused command:

```powershell
. "tools/dev-shell.ps1"; cmake --build --preset debug --target test_voxel_world_manifest test_voxel_world_browser test_voxel_chunk_saver test_voxel_chunk_recovery test_voxel_session voxel_game -- -j1; if ($?) { ctest --preset debug -R "voxel_(world_manifest|world_browser|chunk_saver|chunk_recovery|session)" --output-on-failure }
```

Result: **69/69 entries passed**, zero failed, in **10.98 seconds**. The
production `voxel_game` target also compiled and linked. This is focused
verification only; no native dialog was opened by the tests.

## Complete Debug gate

Commands, run serially with no concurrent build:

```powershell
. "tools/dev-shell.ps1"; cmake --build --preset debug -- -j1
. "tools/dev-shell.ps1"; ctest --preset debug --output-on-failure
```

The complete serialized Debug build exited successfully. The complete suite
passed **2,562/2,562 entries**, zero failed, in **1,185.55 seconds**, including
`check_deps` (test 1, passed in 6.24 seconds). No performance-affecting
rendering, terrain, meshing or layout change is claimed, so behavioral tests are
not presented as frame-time evidence.

## Documentation and exclusions

Updated `apps/CLAUDE.md`, voxel README, architecture, engine roadmap and the
production plan. `apps/voxel_game/textures.rar` and `test_terrain_gen.cpp` are
unrelated and remain untouched and uncommitted. Only explicit T3.7 implementation,
test, documentation and report paths will be staged.

## Open acceptance and follow-ups

- No native world-management create/list/load/rename/delete or visual review was
  performed. Scripted dialogs prove behavior, not native modal integration.
  Android delete remains unavailable because its confirmation API refuses.
- No real production-process edit -> quit -> relaunch, forced-process interruption
  during a save, or interruption between recovery renames was performed.
- No one-hour save-session capture or frame-spike measurement was performed.
  Phase 3 acceptance remains open; the focused suite is not that evidence.
- Native pause/exit, restored-pose and recovery-HUD visual acceptance remain open.
- T2.8's continuously moving ten-minute walk, bounded-moving-memory, no-stall,
  visual-seam and declared-target-GPU gates remain open. The earlier 120-second
  Radeon run stopped at a wall after 43.195 blocks, recorded 18 frames over 50 ms
  (maximum 118.252 ms), then remained stationary.
- Health/survival persistence arrives with T6.4. Unrecorded files are preserved
  by design; this conservative implementation does not reclaim every file in an
  imported legacy directory.

No hardware, long-running interactive, store, legal or device acceptance is
claimed. No network endpoint, telemetry, public relay or store action was used.
