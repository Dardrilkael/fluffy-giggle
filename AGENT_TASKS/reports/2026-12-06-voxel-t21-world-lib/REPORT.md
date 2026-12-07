# T2.1 - create `libs/world` (`ws::world`)

Date: 2026-12-06
Task: `docs/VOXEL_GAME_PRODUCTION_PLAN.md` Phase 2, T2.1 - "Move generic chunk
storage out of `ws::gameplay` as a deliberate API migration (not a copy):
coordinates (`ChunkCoord`, `BlockCoord`, floor-div/mod helpers), chunk
revisions, dirty flags. Add `libs/world/CLAUDE.md`. Keep a thin alias in
`ws::gameplay` for one release then remove."

## What changed

A new header-only lib, `ws::world`, that owns the generic chunk-storage
vocabulary. `libs/gameplay` keeps only its gameplay rules.

### New: `libs/world`

| file | contents |
|---|---|
| `include/ws/world/coords.hpp` | `ChunkCoord`, `BlockCoord`, `floor_div`, `floor_mod`, `chunk_of`, `block_of`, `world_x_of`, `world_z_of` |
| `include/ws/world/chunk_state.hpp` | `DirtyFlag` + `ChunkState` (revision, dirty flags) |
| `include/ws/world/chunked_grid3d.hpp` | `ChunkedGrid3D` - **MOVED** from `ws/gameplay/chunked_grid3d.hpp`, unchanged behavior |
| `CLAUDE.md` | purpose / rules / dependencies / test index |
| `CMakeLists.txt` | INTERFACE target `ws_world` + alias `ws::world`, core-only, `ws_add_test(world ...)` |
| `tests/test_coords.cpp` | floor division, negative decomposition, the `block_of`/`world_*_of` round trip |
| `tests/test_chunk_state.cpp` | revision moves once per NEW dirty flag; never on re-mark or clear |
| `tests/test_chunked_grid3d.cpp` | the moved storage suite, unchanged assertions |

The move is a move, not a copy: `ChunkedGrid3D`'s body is byte-identical
(`x + z*ChunkSizeX + y*ChunkSizeX*ChunkSizeZ` layout, same `try_at`
bounds, same `chunk()` spans). Only the namespace changed. The one
comment added records WHY the streaming work in T2.2 must not reuse it
as-is: its `try_at` divides with plain `/` and `%`, which is only
correct because its bounds checks reject negatives first.

### Why the floor-division helpers are the substance of this task

`ChunkCoord`/`BlockCoord` look like a rename of integers. They are not:
C++ truncates toward zero, so

```
(-1) / 16 == 0        (-1) % 16 == -15
```

puts world x = -1 into chunk 0 at local x = -15 - outside that chunk's
own span, silently aliasing a neighbor's memory. `libs/world/coords.hpp`
rounds toward negative infinity (`floor_div(-1,16) == -1`,
`floor_mod(-1,16) == 15`), so the mapping is correct for every sign, and
`block_of`/`world_*_of` are pinned as a round trip over a sign-mixed
sample table. `test_coords.cpp` asserts that the truncating answers
DIFFER from the floor answers at exactly those inputs - the property
that makes the header non-redundant.

The fixed 256x256 world cannot hit this today: its bounds checks reject a
negative coordinate before the division runs. A streaming world has no
such wall (the player walks west of x=0), which is why this is a Phase-2
task and not a cleanup.

### `ChunkState`: revision and dirty flags stay two facts

Deliberately not folded into one counter:

- `revision` moves when a job holding the old number must discard. The
  async mesher records the revision it started from; on delivery a
  mismatch means the cells moved underneath it.
- `dirty` answers which pass still owes work.

`mark_dirty` bumps the revision only for the flags that were NOT already
set, so two edits before the mesher wakes leave the chunk dirty once, and
only the first edit moves the revision. Otherwise the second edit would
make a job that started after the first decide its result is stale -
the wrong answer, since the meshing it did is still the newest content
either way. `clear_dirty` never touches the revision (clearing is not a
content change); `bump_revision` is the escape hatch for a content change
that owes no pass. Every one of those cases is a test case.

### Migration surface

Two include sites existed, plus the test TU. All three are now on the
ws::world path:

- `apps/voxel_game/src/world.hpp:41` - now `<ws/world/chunked_grid3d.hpp>`,
  `BlockStorage` spelled `ws::world::ChunkedGrid3D`. No behavioral change.
- `ws::gameplay::ChunkedGrid3D` - now a using-alias forwarding to
  `ws::world::ChunkedGrid3D`, pinned by the new
  `libs/gameplay/tests/test_chunked_grid_alias.cpp` (a `static_assert`
  that the two spellings are the SAME type, so the implementation can
  never be forked back into gameplay). Remove in the release after
  T2.1 lands.
- `libs/gameplay/tests/test_chunked_grid3d.cpp` - moved to
  `libs/world/tests/` verbatim (only the include line changed).

CMake: `world` registered in `cmake/WsHelpers.cmake` (`DEPENDS core`) and
`libs/CMakeLists.txt` before the gameplay block; `gameplay` now
`DEPENDS core world`; the voxel app and its six test targets link
`ws::world`; `test_world` added to both the CI build and run target
lists.

## Commands run

```
cmake --preset debug
cmake --build --preset debug --target test_world test_gameplay_inventory voxel_game
build\debug\bin\test_world
build\debug\bin\test_gameplay_inventory
ctest --preset debug -R "world|gameplay|voxel"
ctest --preset debug
```
```

## Result

`cmake --preset debug` clean (the new lib is picked up by the gating
closure: `world` registered in `cmake/WsHelpers.cmake`, `gameplay` now
`DEPENDS core world`).

Targeted runs first:

| suite | result |
|---|---|
| `test_world` (new, 15 cases / 105 assertions) | SUCCESS |
| `test_gameplay_inventory` (now carries the alias test, 11 cases / 112 assertions) | SUCCESS |
| `ctest -R "world\|gameplay\|voxel"` | 173/173 passed (70.5 s) |

One build break found and fixed during the task: the first link of
`test_world` failed with 28 LNK2019/LNK1120 - the target had no TU
defining `DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN` (the repo convention, one
per test target). `tests/test_coords.cpp` now owns it, and the other two
TUs carry the same "no main here" comment `libs/math` and
`libs/physics` use. Nothing else in the lib needed changing: the
compiles were clean under `/W4 /WX` on the first attempt.

Full suite: **2397/2397 passed (362.75 s)**, exit 0, stderr clean. That
count includes `check_deps` (the workspace-rule test - no third-party
header leaked into the new lib's public headers) and all 15 `world.*`
cases, which ctest registers individually through doctest's ctest
integration.

Where the cases now live:

- `world.*` - 15 cases (3 of them the `chunked grid` suite moved out of
  gameplay, 12 new: 5 coords + 7 chunk-state).
- `gameplay_inventory.*` - 11 cases (the original 10 + the new
  `chunked grid alias` case guarding the one-release forwarding alias).

## Notes / follow-ups

- T2.2 (sparse chunk directory) is the consumer of `coords.hpp`: replace
  `kWorldChunksX/Z` + the fixed `ChunkedGrid3D` with a hash-map directory
  over per-chunk dense storage. `ChunkState` already carries the
  revision/dirty shape that task's explicit chunk-state machine needs.
- `libs/world/CLAUDE.md`'s "Dependencies" section names the alias-removal
  release so the T2.1 follow-up is not forgotten.