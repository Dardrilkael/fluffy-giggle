# T3.2 — atomic VXRG region files

Date: 2026-12-09
Task: `docs/VOXEL_GAME_PRODUCTION_PLAN.md` Phase 3, T3.2
Status: implementation, focused verification and complete Debug gate passed; ready for delivery

## Scope and ownership

Implemented the app-owned sparse region container in:

- `apps/voxel_game/src/persistence/region_store.hpp`
- `apps/voxel_game/src/persistence/region_store.cpp`
- `apps/voxel_game/tests/test_region_store.cpp`

The stable VXCH/VXRG wire contract is `libs/world/FORMAT.md`. `ws::world`
remains generic, header-only and core-only. It gained no block, biome,
persistence or file-I/O API. `voxel_game` now links `ws::settings` for the
existing `FileSystem` seam; every region read, write, rename, remove and
existence check goes through that interface.

T3.2 deliberately does **not** connect the store to normal Play. Saved-first
streaming, save-only-edited revisions and compatibility policy are T3.3;
bounded asynchronous saving and recovery ordering are T3.4; live quarantine and
regeneration are T3.5. Editing and quitting still loses edits, and player or
inventory state is not saved.

No third-party dependency, binary fixture, generated package or archive was
added. Tests construct byte strings in C++ source and use an in-memory fake
filesystem.

## VXRG version 1

One `r.<region-x>.<region-z>.vxr` file holds up to 32×32 = 1,024 complete VXCH
records. `ws::world::floor_div` and `floor_mod` map signed chunk coordinates to
region/local coordinates. Slots are X-fastest, then Z:

```text
slot = local-z * 32 + local-x
```

Pinned boundary examples include:

- chunk `(-1,-1)` → region `(-1,-1)`, local `(31,31)`, slot 1023;
- chunk `(-32,-32)` → region `(-1,-1)`, slot 0;
- chunk `(-33,-33)` → region `(-2,-2)`, local `(31,31)`, slot 1023;
- chunk `(-64,-64)` → region `(-2,-2)`, slot 0;
- chunks `(31,31)` and `(32,32)` → slots 1023 and 0 in regions `(0,0)` and
  `(1,1)` respectively.

The fixed little-endian header is 32 bytes: `VXRG` magic, format/header
versions, 32×32 dimensions, signed region identity, 1,024 entries of 12 bytes,
payload length and CRC-32. The 12,288-byte directory begins at byte 32; record
data begins at byte 12,320. Each entry stores an absolute `u32` offset, complete
VXCH `u32` length and zero reserved `u32`.

Empty entries have zero offset and length. Occupied records are contiguous and
ordered by increasing slot, with no gaps, overlap, noncanonical offsets or
trailing bytes. The stored region identity must match the filename-derived
region, and every embedded VXCH coordinate must match its region slot. A
12,320-byte bounded copy clears header bytes 28..31 for CRC verification. The
same CRC-32/ISO-HDLC as VXCH covers the header and complete directory; each VXCH
record retains its own header and payload checksums.

The accepted record bound is 131,640 bytes (56-byte header + 32,768×4-byte
maximum RLE stream + 512-byte metadata), and the accepted file bound is
134,811,680 bytes. These are defensive parser limits, not normal encoded sizes.
The existing whole-file `FileSystem::read` completes before the store can reject
an oversized result; T3.4 must preserve bounded admission when disk work moves
to workers. Directory lengths never directly control an unbounded allocation.

## Atomic update and corruption preservation

`RegionStore::save_chunk` performs this sequence:

1. encode the replacement chunk before touching the filesystem;
2. remove a stale sibling `<region>.tmp`, failing explicitly if cleanup fails;
3. read and parse the old region when present;
4. validate every occupied old VXCH record and its expected slot coordinates;
5. rebuild the entire region in deterministic slot order, copying every
   unaffected old record byte-for-byte;
6. call `FileSystem::write`, whose standard implementation writes a fixed
   sibling temporary file and renames it over the destination;
7. on write/rename failure, preserve the old region and make a best-effort
   temporary-file cleanup.

One writer owns each path. The store does not add directory enumeration or
creation and does not widen `FileSystem`.

A load validates the requested embedded record. A healthy record can therefore
be loaded even if another slot is corrupt. Saving is deliberately stricter: it
refuses to replace a region containing any invalid old record. Missing files or
empty slots return `RegionError::not_found`; malformed directories, trailing
bytes, truncation and embedded corruption remain distinct failures. No error is
silently treated as a chunk that should be regenerated.

## Focused coverage

Eleven test cases cover:

1. signed floor mapping, region filenames and the standard CRC check value;
2. sparse round trips, exact offsets, empty slots, negative regions and
   deterministic re-save bytes;
3. replacement of one slot with byte-for-byte preservation of every other VXCH;
4. stale-temp removal, one atomic write and failed stale-temp cleanup;
5. short writes, failed writes/rename and preservation of the previous region;
6. read failures and short reads at the header, directory, payload and final
   byte;
7. trailing-byte rejection without overwriting the evidence;
8. bad magic, unsupported version, header size/dimensions/identity/directory
   shape/length and checksum corruption;
9. reserved fields, invalid empty/record entries, undersized records,
   noncanonical offsets, overlap and directory/payload disagreement;
10. wrong embedded coordinates, payload corruption, healthy-neighbor loading and
    refusal to save over invalid old records;
11. missing files, empty slots and malformed in-memory chunks without a write.

The fake filesystem performs `write` as temporary write plus `rename`, models
short reads/writes and injects read, write, rename and remove failures. A failed
rename leaves the old destination untouched. Call counters verify that rejected
inputs do not attempt writes.

## Development failures and corrections

The first focused build was mistakenly invoked through Bash as:

```bash
. ./tools/dev-shell.ps1; cmake --build --preset debug --target test_voxel_region_store voxel_game -- -j1
```

That used PowerShell syntax in the wrong shell and then compiled without the
MSVC environment, producing `C1083: Cannot open include file 'cstddef'`. The
cause was the missing MSVC setup, not a source header. The build was rerun
through the PowerShell tool with `tools/dev-shell.ps1`; both targets compiled
and linked under `/W4 /WX`. Builds remained serialized.

The first direct test run passed 10/11 cases and 2,314/2,315 assertions. The
failed expectation incorrectly assigned chunk `(-33,-33)` to slot 0. Floor
division places it in region `(-2,-2)`, local `(31,31)`, slot 1023. The test was
corrected and an additional `(-64,-64) → slot 0` boundary assertion was added.
The implementation's mapping was not changed. CTest initially reported both the
individual case and aggregate suite entry as failed for this same assertion;
both passed after correction.

## Focused commands and results

Final focused build (after automatic CMake regeneration):

```powershell
. ./tools/dev-shell.ps1; cmake --build --preset debug --target test_voxel_region_store -- -j1
```

The game target was also built successfully with:

```powershell
. ./tools/dev-shell.ps1; cmake --build --preset debug --target test_voxel_region_store voxel_game -- -j1
```

Focused CTest:

```powershell
. ./tools/dev-shell.ps1; ctest --preset debug -R 'voxel_region_store' --output-on-failure
```

Result: **12/12 CTest entries passed**, zero failed, 0.65 seconds total. The 12
entries are the 11 discovered cases plus the legacy aggregate suite entry.

Direct assertion count:

```powershell
& ./build/debug/bin/test_voxel_region_store.exe
```

Result: **11/11 test cases and 2,316/2,316 assertions passed**.

## Complete Debug gate

Complete build command:

```powershell
. ./tools/dev-shell.ps1; cmake --build --preset debug -- -j1
```

Result: passed (exit code 0). The complete target regenerated dependency
information and left the workspace fully built; no concurrent build was run.

Complete suite command:

```powershell
. ./tools/dev-shell.ps1; ctest --preset debug --output-on-failure
```

Result: **2,497/2,497 tests passed**, zero failed, in 1,029.45 seconds.
`check_deps` passed in 6.14 seconds as test 1. The complete suite exited with
code 0; no test was skipped. No test output or source was changed to obtain
this result.

## Documentation and exclusions

Updated:

- `libs/world/FORMAT.md` and `libs/world/CLAUDE.md`;
- `apps/CLAUDE.md`;
- `apps/voxel_game/README.md` known limits and source map;
- `apps/voxel_game/ARCHITECTURE.md`;
- `apps/voxel_game/VOXEL_ENGINE_ROADMAP.md`;
- `docs/VOXEL_GAME_PRODUCTION_PLAN.md` T3.2 entry;
- `apps/voxel_game/CMakeLists.txt` for the app source, `ws::settings` dependency
  and focused test.

`apps/voxel_game/textures.rar` and `test_terrain_gen.cpp` are unrelated and must
remain untouched and uncommitted. Stage only explicit T3.2 paths.

## Open acceptance and follow-ups

- No real-world Play session uses `RegionStore`; focused tests use the fake
  filesystem and do not claim edit → quit → relaunch acceptance.
- T3.3: saved-first/save-only-edited streaming and explicit version policy.
- T3.4: bounded asynchronous snapshots/writes, autosave and recovery ordering.
- T3.5: live quarantine/regeneration and bounded truncation/bit-flip fuzzing.
- T3.6/T3.7: session/player state and world management.
- Phase 3 interrupted-process save and one-hour no-frame-spike acceptance remain
  open. A fake failed rename is not a kill-9 power-loss test.
- T2.8's continuously moving ten-minute walk, visual-seam, no-stall,
  bounded-moving-memory and declared-target-GPU gates remain open. The earlier
  120-second Radeon run stopped at a terrain wall and is not that evidence.

No hardware, long-running save, store, legal or device acceptance is claimed.
