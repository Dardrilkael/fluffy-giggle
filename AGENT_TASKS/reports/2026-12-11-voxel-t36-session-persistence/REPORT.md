# T3.6 — complete player/world session persistence

Date: 2026-12-11
Task: `docs/VOXEL_GAME_PRODUCTION_PLAN.md` Phase 3, T3.6
Status: implementation and complete Debug verification passed

## Scope and ownership

Implemented complete production session loading and saving:

- `apps/voxel_game/src/persistence/session_snapshot.{hpp,cpp}`: immutable v2
  session value, validation, explicit migration, unknown-field retention and
  `ws::settings::json` encoding.
- `apps/voxel_game/src/persistence/chunk_saver.{hpp,cpp}`: worker-side session
  loading/encoding, complete snapshots in save batches and final-commit ordering.
- `apps/voxel_game/src/gameplay_session.{hpp,cpp}`: exact progress replacement,
  game time and resident/collision-clear pose restoration.
- `apps/voxel_game/src/main.cpp`: load-before-stream/save startup, saved-position
  streaming, safe-spawn fallback and fresh orderly-exit snapshots.
- `apps/voxel_game/src/settings.hpp` and `settings_menu.hpp`: separate persisted
  settings data from UI layout.
- `libs/physics`: exact character pose access/restoration.

All JSON parsing, migration, encoding and FileSystem work runs on the existing
one-thread disk pool. Workers receive copied immutable snapshots and return owned
results. Only the owner adopts loaded progress or mutates controller, world and
renderer state. No third-party public dependency or app-side native file API was
added. All fixtures are source text and in-memory fake filesystems.

## Session contract

`saves/seed-<seed>/session.json` version 2 contains:

- seed, generator version and content version;
- world name and creation Unix timestamp;
- nonnegative game time and selected hotbar slot;
- mouse sensitivity, field of view and render-distance settings;
- exact position, velocity, yaw and pitch;
- exactly 27 inventory slot objects with item, count and per-stack wear.

`ws::settings::Migrations` explicitly upgrades identity-only version 1 with
metadata, settings, hotbar and empty-inventory defaults. It supplies no saved
pose, so a migrated world uses the production safe-spawn path rather than a
fabricated location. New/missing worlds retain starter supplies and receive a
current creation timestamp; exact loaded progress replaces starter supplies
instead of merging with them.

Unknown root, settings, player, position/velocity and per-slot fields are copied
from the retained document and known fields are replaced on save. Newer versions,
identity mismatches, malformed JSON/schema/settings/metadata and noncanonical
inventory values fail closed. Empty stacks must be canonical; tools require one
item and valid wear; ordinary stacks require zero wear and at most 64 items.
Pending or rejected initial loads cannot be overwritten by autosave or shutdown.
In particular, an unsupported future version remains byte-for-byte untouched.

A structurally valid player object with unsafe or nonfinite-after-float-narrowing
values decodes as no saved pose without discarding valid inventory, time or
settings. Nonfinite live metadata, settings and poses are rejected before JSON
writing rather than becoming JSON `null`. Integral JSON values are accepted for
numeric real fields where narrowing and range checks permit.

## Restore and commit protocol

Production loads and adopts the session before starting streaming or saving.
Loaded settings apply before effective streamer configuration, with an explicit
benchmark render-distance override reapplied. Saved X/Z selects the streaming
focus when it lies within the finite production plan. The exact Y, velocity and
look remain in the pending pose.

The controller API restores bitwise-exact position/velocity/yaw/pitch, preserves
yaw without normalization, rejects invalid pitch/nonfinite input without changing
the old pose, and clears grounded/coyote/jump-buffer state on success. Session
restore additionally requires every chunk overlapped by the player's AABB to be
resident and the collision volume to be clear. A rejected saved pose permanently
switches this entry to the sampler-selected safe spawn; other valid progress is
retained and the bad target is not repeatedly retried.

Every batch carries a complete `SessionSnapshot`, including when all chunks are
clean. Its worker-side commit order is:

```text
encode complete session
-> ensure world and region directories
-> recovery content, then marker
-> atomically commit immutable chunk snapshots
-> atomically commit session.json only if every chunk committed
-> owner integrates exact-revision outcomes
-> after all dirty work drains, remove marker then recovery content
```

Five-second autosaves therefore capture moving player/time state without writing
clean regions. Orderly exit refreshes live fields and performs a final flush.
A changed final snapshot following an older active batch forces a fresh session
batch after the old one drains; an identical snapshot reuses the active commit.
Failures always retain retry state. Existing exact-revision chunk acknowledgement,
bounded snapshots/completions and failure semantics are unchanged.

## Focused coverage

New tests cover:

1. every v2 field, bitwise float round trips and per-slot tool wear;
2. explicit identity-only v1 migration and safe-spawn absence of pose;
3. unknown root and nested fields across load/save;
4. unsupported future versions and incompatible world identity;
5. malformed documents and noncanonical inventory rejection;
6. unsafe-pose fallback without loss of other progress;
7. rejection of nonfinite live values before JSON serialization;
8. integral JSON numeric fields;
9. exact controller restore, invalid-input preservation and jump-state clearing;
10. exact gameplay progress replacement, selected hotbar and advancing game time;
11. clear resident pose acceptance, colliding/unloaded rejection and rollback;
12. deterministic edit -> quit -> relaunch of edited chunks and every session
    field through a fresh save service;
13. periodic session saves with no dirty chunks or region writes;
14. changed final state following an older active save;
15. missing-session loading distinct from an existing document;
16. rejected future-version load preventing update/flush overwrites and leaving
    original bytes and dirty revisions unchanged.

Final focused command through the MSVC development shell:

```powershell
. "tools/dev-shell.ps1"; ctest --preset debug -R "^(voxel_session|voxel_chunk_saver|voxel_chunk_recovery|physics\.character controller)" --output-on-failure
```

Result: **57/57 entries passed**, zero failed, in 13.18 seconds. This comprises
six character-controller entries, gameplay-session cases plus aggregate, 15
chunk-saver entries, chunk-recovery entries plus aggregate, and nine
session-persistence entries. The production `voxel_game` executable also built
and linked successfully. This is focused verification only.

## Development failures and corrections

### Saved pose outside the local collision grid

An early gameplay test accepted a restore at X=100.5 in an unloaded chunk.
`World::collision_grid()` covers only loaded bounds plus a one-chunk halo; its
unloaded-is-solid callback cannot help when the entire AABB is outside the grid's
own extent. `Session::restore_player_pose` now explicitly validates every
overlapping chunk using floor/ceil block bounds, checked integer conversions and
`ws::world::block_of`, then checks collision overlap. Failure restores the old
controller pose. The focused pose tests pass afterward.

### Changed final session versus duplicate commits

The first explicit-final-snapshot implementation unconditionally requested a new
flush. Existing tests observed two session commits even when the active batch
already contained the identical final state. The saver now retains
`active_session_` and compares all live and retained fields. An identical active
commit is reused; a changed final state forces a follow-up; retry states always
retry. All 15 saver entries pass afterward, including two commits when a gated
older batch has time 1 and the final snapshot has time 2/different pitch.

### Transient Windows executable lock

One serialized production link reported:

```text
LNK1104: cannot open file 'bin\voxel_game.exe'
```

A serialized retry of the same target linked successfully. This was an environment
event, not represented as a clean first attempt or a remaining source failure.

## Complete Debug gate

Commands to be run serially, with no concurrent build:

```powershell
. "tools/dev-shell.ps1"; cmake --build --preset debug -- -j1
. "tools/dev-shell.ps1"; ctest --preset debug --output-on-failure
```

Complete build result: passed (exit code 0), including the production app and all
T3.6 test executables.

The first complete suite finished **2,542/2,544 entries passed** in 1,451.90
seconds. `check_deps` and every voxel entry passed, including all new session
coverage. Two unrelated aggregate tests failed:

- `physics`: `test_world_2d_box2d.cpp:1374`, steady-state allocation counter
  observed four allocations (one failed assertion among 16,825);
- `ai_gen_trainer_smoke`: the existing real-interrupt timing case observed
  `completed_epochs: 3` where it expected 2.

The isolated recheck command was:

```powershell
. "tools/dev-shell.ps1"; ctest --preset debug -R "^(physics|ai_gen_trainer_smoke)$" --output-on-failure
```

Both passed: **2/2 entries**, zero failed, in 22.98 seconds. These are the same
unrelated aggregate flakes recorded in earlier voxel task reports; no unrelated
source or test was changed.

A second complete Debug suite then passed: **2,544/2,544 entries**, zero failed,
in **1,019.40 seconds**. This includes `check_deps`, every voxel/session test and
both previously flaky aggregates. `git diff --check` reported no whitespace
errors (only the working copy's LF-to-CRLF conversion warnings).

No rendering, terrain or layout performance change is claimed. Behavioral tests
are not frame-time evidence, so no Release performance benchmark was required.

## Documentation and exclusions

Updated `libs/physics/CLAUDE.md`, `apps/CLAUDE.md`, voxel README, architecture,
engine roadmap and the production plan. `apps/voxel_game/textures.rar` and
`test_terrain_gen.cpp` are unrelated and remain untouched and uncommitted. Only
explicit T3.6 implementation, test, documentation and report paths will be staged.

## Open acceptance and follow-ups

- No real production-process edit -> quit -> relaunch was performed. Deterministic
  reconstruction through a fresh service proves the mechanism, not native startup,
  window teardown or interactive integration.
- No forced-process interruption during a real save or between recovery renames
  was performed. Atomic rename does not make the recovery pair transactional.
- No native visual inspection of restored pose/progress or the recovery HUD was
  performed, and no native pause/exit workflow acceptance is claimed.
- No one-hour save-session capture or frame-spike measurement was performed.
  Phase 3 acceptance remains open.
- T3.7 owns the world manifest and create/list/load/rename/delete UI. Health and
  survival persistence arrive with T6.4.
- T2.8's continuously moving ten-minute walk, visual-seam, no-stall,
  bounded-moving-memory and declared-target-GPU gates remain open. The earlier
  120-second Radeon run stopped at a terrain wall after 43.195 blocks, recorded
  18 frames over 50 ms (maximum 118.252 ms), then remained stationary. It is not
  moving, no-stall or target-GPU evidence.

No hardware, long-running interactive, store, legal or device acceptance is
claimed. No network endpoint, telemetry, public relay or store action was used.
