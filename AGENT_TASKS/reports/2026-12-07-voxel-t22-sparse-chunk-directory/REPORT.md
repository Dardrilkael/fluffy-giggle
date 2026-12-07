# T2.2 - sparse chunk directory

Date: 2026-12-07
Task: `docs/VOXEL_GAME_PRODUCTION_PLAN.md` Phase 2, T2.2 - "Replace fixed
`kWorldChunksX/Z` and `ChunkedGrid3D<..., 16, 16, ...>` with a hash-map
directory of loaded chunks + dense contiguous per-chunk storage. Remove
`kWorldSizeX/Z`, `kChunkCount`, `chunk_slot()`, and `column_metadata_` as
fixed arrays; per-column metadata moves into the chunk."

## What changed

The world is no longer a volume. It is a SET: the chunks that are loaded.

### New in `ws::world`: `chunk_directory.hpp`

`ChunkDirectory<ChunkT>` - the generic sparse store, address -> chunk:

| member | contract |
|---|---|
| `load(address)` | creates or returns the existing chunk (idempotent) |
| `find(address)` | nullptr for an unloaded address; **never mutates** |
| `unload(address)` | erases; destroys the payload, not just the address |
| `clear()` / `size()` / `empty()` | the obvious set operations |
| `for_each(visit)` | the whole loaded set, deterministic order |
| `bounds()` | the loaded box, recomputed (min/max over the live entries) |

Storage is dense and contiguous INSIDE a chunk and sparse BETWEEN chunks.
A chunk must be constructible from its own `ChunkCoord` (static_assert), so
the address a store keys by is always carried by the payload.

### `World` is now `ChunkDirectory<Chunk>` plus its payload

The game's `Chunk` (blocks + per-column metadata + `ChunkState`) is
unchanged in layout; it just lives in the directory instead of a fixed
volume's slot. The API gained the loaded-set surface:

```cpp
const Chunk* find_chunk(int cx, int cz) const noexcept;
Chunk*       find_chunk(int cx, int cz) noexcept;
bool         has_chunk(int cx, int cz) const noexcept;
Chunk&       load_chunk(int cx, int cz);      // idempotent, ref-stable
bool         unload_chunk(int cx, int cz) noexcept;
std::size_t  chunk_count() const noexcept;
template <class Fn> void for_each_chunk(Fn&&) const;  // (cx, cz)
```

**Reads never materialize; writes refuse.** `block_at` of an unloaded chunk
answers air, `column_metadata` answers defaults, a failed `find` in
`set_block`/`set_column_metadata` returns false. That asymmetry is the whole
security model for streaming: a probe that conjured a chunk would leak it,
and an edit that conjured one would make existence a side effect of
gameplay. Only a caller that has DECIDED the chunk should exist calls
`load_chunk` - the terrain import, for one, now loads the seed region
explicitly before its write loop, which is the streaming contract in
miniature.

### The floor-division fix, twice over

`block_at`/`set_block` decompose world coordinates with
`ws::world::block_of`, not `/` and `%`:

```cpp
const auto cell = ws::world::block_of(x, y, z, kChunkSizeX, kChunkSizeZ);
```

`(-1) / 16 == 0` in C++, so the old arithmetic put world x = -1 into chunk
0 at local x = -15 - outside that chunk's span and aliasing its cell 0. The
fixed world's bounds checks hid this; a streaming world has none. The same
bug was live in `Session::note_edit_around` (a seam edit at x = -1 attributed
the rebuild to chunk 0 and its `x % 16 == 0` seam test never fired), now
also routed through `block_of`.

### Removed

`kWorldChunksX/Z`, `kWorldSizeX/Z`, `kChunkCount`, `chunk_slot()`,
`upload_cursor_`, `column_metadata_`, and `BlockStorage` (the old
`try_at`-style volume). What survives is `kSeedChunksX/Z` / `kSeedSizeX/Z`
- the 16x16 region the loader fills - documented as a loader choice, NOT an
extent, with T2.4 (sampler regions) and T2.8 (spawn/boundaries) named as
the tasks that retire it.

### Consumers reworked to address-keyed indexing

| consumer | was | now |
|---|---|---|
| `AsyncChunkMesher` | `slot_of(cx,cz)` into `array<_, kChunkCount>` revision/result books | `map<ChunkCoord, _, ChunkAddressLess>`; the bounds check became `world.has_chunk()`; `kQueueCapacity` is an independent 256 (queue depth, not a world size) |
| `VoxelRenderer::process_completed` | swept the slot grid from a rotating `upload_cursor_` | walks `world.for_each_chunk`, no cursor (a result not taken this frame is asked again next) |
| `VoxelRenderer::rebuild_all` | double loop over the fixed extent | `for_each_chunk` in the directory's own order |
| `draw_world` | `array<bool, kWorldChunksX*kWorldChunksZ>` frustum/visible tables indexed by slot | per-mesh `FrameVisibility` parallel to `chunk_meshes_`, one AABB test per contiguous chunk run, `AlphaEntry` scratch with retained capacity |
| `World::collision_grid` | fixed `IVec3{kWorldSizeX, kChunkSizeY, kWorldSizeZ}` at the origin | the loaded box's extent and min corner; an empty world answers a 1x1x1 box so `valid()` stays true and every query misses |
| `Session::spawn` | bounds test against `kWorldSizeX/Z` | `has_chunk` of the probed column |
| `terrain_world_io.cpp` | `kWorldSizeX/Z` as the map extent | `kSeedSizeX/Z`, commented as map policy |

## Deliberate deviations

**Ordered `std::map`, not a hash map.** The plan says "hash-map directory";
the lattice of loaded chunks does not care. What does care is that
`draw_world`, `rebuild_all` and `process_completed` walk the loaded set
every frame, and `ws::world`'s rule (CLAUDE.md) is that iteration order is
deterministic - a hash order would make the same build produce a different
draw sequence, which breaks the frame-comparison GPU tests' premise. The
z-major comparator (`ChunkAddressLess`) reproduces the old
`cz * kWorldChunksX + cx` slot order exactly, so no consumer observed a
reordering. Cost is a constant factor on insert/lookup, paid once per load,
not per frame.

**`is_exposed` treats an unloaded neighbour as solid.** The old border rule
read out-of-bounds as solid so the edge's outboard faces were not reachable.
The streaming generalization is the same answer for a chunk that simply is
not loaded yet - which is what makes streaming invisible to the mesher (load
the neighbour and the same face opens, asserted in
`test_world_directory.cpp`).

**`snapshot_chunk` lost its extent guard instead of gaining one.** An
unloaded chunk snapshots as all-air, which meshes to nothing; that is the
guard, implied by the data. `emit_quad`'s chunk-origin arithmetic is
equally honest at a negative address.

## Not done here (recorded for T2.3)

The mesher's revision/result books grow per DISTINCT chunk ever meshed and
are never pruned. That is the same unbounded growth the fixed world's
arrays did not have, and it is T2.3's lifecycle (evictable state) that
reclaims them. The queue capacity is independent of the loaded set, so the
in-flight memory is bounded; only the bookkeeping accrues.

## Verification

- `cmake --preset debug` + full build: green.
- `ctest --preset debug`: all suites pass, including `voxel_logic`
  (`tests/test_world_directory.cpp`) and `world`.
- `tools/check_deps.ps1` runs with the suites and passes: no third-party
  header moved under `libs/*/include/`.

### What the new suite caught in the new suite

Three of the fifteen new cases failed on the first run, and each failure was
the sparse contract contradicting an assumption I had carried over from the
fixed world:

- **`generate loads exactly the seed region`** asserted a block at
  `y = kChunkSizeY - 5`. Under the fixed world that read a filled cell; here
  it reads open sky (the terrain sits near `y = 46`, the fill stops below).
  The test now samples `surface_height` and checks the top of the column is
  air - the seed region is a set of chunks with terrain in them, not a
  filled volume.
- **`chunk boundaries do not alias each other`** wrote into chunk 1 without
  loading it, and the write was refused. That refusal is exactly the new
  contract, so the test was wrong, not the code - it now loads chunk 1 and
  asserts chunk 0 still never appears.
- **`an edit marks the chunk dirty exactly once`** asserted a second
  distinct edit bumps the revision. `ChunkState::mark_dirty` bumps only for
  flags not already set, so the second edit (still owing the same mesh) does
  NOT move the revision - that is the coalescing the async mesher's
  newest-wins path depends on. The case now pins the real sequence:
  one revision for the first edit (two flags), none while dirty, none on
  clear, one more after the flags are cleared.

The lesson is the T2.2 one: every "obviously true" fact about blocks at an
address was a fact about the fixed volume, and dropping the volume is what
exposes which facts were the volume's and which were the model's.

## Files

| file | change |
|---|---|
| `libs/world/include/ws/world/chunk_directory.hpp` | **new** - `ChunkDirectory<ChunkT>` + `ChunkAddressLess` + `Box` |
| `libs/world/tests/test_chunk_directory.cpp` | **new** - 10 cases: load-once, lookup-never-creates, unload-destroys (counted), clear, reference stability, the pinned z-major walk, const walk, sign-mixed bounds narrowing, the empty directory's default box, negative addresses |
| `libs/world/CMakeLists.txt` | the new test TU |
| `libs/world/CLAUDE.md` | contents + "a directory lookup never mutates" + "iteration order is deterministic" |
| `apps/voxel_game/src/world.hpp` | `Chunk` payload, `ChunkStore` alias, the loaded-set API, seed-region constants |
| `apps/voxel_game/src/world.cpp` | every accessor re-routed; `block_of` decomposition; dirty flags on edit; extent-from-bounds collision grid |
| `apps/voxel_game/src/async_mesher.hpp` | address-keyed books, `has_chunk` gate, independent queue depth |
| `apps/voxel_game/src/renderer.hpp/.cpp` | `process_completed(world, ...)`, `for_each_chunk` rebuilds, run-based frustum/visibility, retained alpha scratch |
| `apps/voxel_game/src/gameplay_session.cpp` | `has_chunk` spawn probe, `block_of` seam attribution, neighbor gating |
| `apps/voxel_game/src/main.cpp` | per-chunk averages divide by `chunk_count()`; `process_completed` takes the world |
| `apps/voxel_game/src/terrain_import.cpp` | `kSeedSizeX/Z` preflight + explicit seed-region load before the writes |
| `apps/voxel_game/src/terrain_world_io.cpp` | `kSeedSizeX/Z` (map extent policy) |
| `apps/voxel_game/tests/test_world_directory.cpp` | **new** - 17 cases: the contract through the game's own `World` |
| `apps/voxel_game/CMakeLists.txt` | the new test TU in `voxel_logic` |
| `docs/VOXEL_GAME_PRODUCTION_PLAN.md` | T2.2 ticked |
| `apps/voxel_game/VOXEL_ENGINE_ROADMAP.md` | phase 5 line ticked |
| `apps/CLAUDE.md`, `apps/voxel_game/ARCHITECTURE.md` | the "fixed 256x256x64 world" claims corrected to seed-region-of-a-sparse-world |