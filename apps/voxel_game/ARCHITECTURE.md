# Voxel game: reusable library boundaries

The app is a composition layer. Algorithms and policies that can stand alone
live in the workspace libraries; the app retains the block vocabulary,
resource pack, world rules, and rendering composition.

The desktop shell is a thin composition (`main.cpp`, the T1.2
decomposition): the ws::ui App hooks wire the app-owned modules, each
owning one seam:

| Module | Owns |
|---|---|
| `input_mapper.hpp` | events + raw key state into one frame's semantic intents; the look accumulator and the modal click latch |
| `gameplay_session.hpp/.cpp` | world + player + inventory + hotbar + mining; edits and sounds queue out as plain events (no UI, no GPU, no audio device) |
| `game_state.hpp` | the UI state machine; the one place deciding cursor and gameplay-input ownership |
| `hud.hpp/.cpp` | crosshair, mining bar, hotbar and stats painting, plus the fps counter |
| `menus.hpp/.cpp` | entry/pause/settings/inventory painting and the engine-free click resolution |
| `screens.hpp/.cpp` | the per-state frame bodies over the module bundle |
| `world_loader.hpp/.cpp` | the title screen's seed lifecycle: async production-sampler pre-warm, optional PNG previews and the env-var terrain import |
| `production_terrain.hpp/.cpp` | pure typed-region → owned-chunk generation, finite-plan admission and the signed-game/plan coordinate boundary |
| `chunk_streamer.hpp/.cpp` | owner-thread request admission, distance priorities, cancellation, bounded Result adoption and farthest-first eviction; generation itself is an immutable-input `ws::jobs` task |
| `audio_bridge.hpp/.cpp` | the session's sound events to the device (early reflections through `voxel_audio.hpp`) |

The headless session suite (`test_voxel_session`) drives the gameplay
session by scripted intents with no window or GPU.
`terrain_world_io.cpp` owns optional RGBA v2 preview generation and the
bounded PNG import adapter. Both optional export and production Play create
the same finite production sampler. Play pre-warms hydrology on a background
future without producing files; `ProductionTerrainGenerator` workers then
sample typed 16×16 regions and return owned chunks. Only the owner thread
adopts chunks, requests meshes and uploads them. No renderer or world-storage
object is accessed by a worker. PNG import remains an explicit bounded
developer path and does a full-world replacement; normal Play does not call
it or synchronously rebuild all meshes.

The voxel world's ownership boundary is CPU-only: `World` owns a sparse
`ws::world::ChunkDirectory<Chunk>` and builds renderer-independent CPU mesh
snapshots. `ChunkState` carries the generic lifecycle; `ChunkStreamer` and
`VoxelRenderer` advance it only on the owner thread. Generation and meshing
run on the same `ws::jobs::JobSystem`, with immutable inputs, distance
priorities, cooperative cancellation and returned Results. `VoxelRenderer`
owns GPU handles and performs upload/destruction/draw work on the render
thread. Unload first cancels/reclaims the address's mesh job and then drops
its CPU/GPU payloads; unsaved chunks and chunks in `saving` are retained.

## Shared code

| Responsibility | Library API | Design / hot-path contract |
|---|---|---|
| Character movement | `ws::physics3d::CharacterController` | Direct C++ type, no wrapper object or virtual dispatch. Collision uses the existing zero-copy `VoxelGrid3D` view. |
| Voxel traversal and swept collision | `ws::physics3d::VoxelGrid3D` | Existing function-pointer occupancy seam; no world copy and work stays local to the ray or swept bounds. |
| Chunk storage and lifecycle | `ws::world::ChunkDirectory`, `ChunkState` | Sparse address-keyed loaded set with deterministic z-major iteration; dense contiguous storage per chunk. Reads never materialize chunks and writes refuse unloaded ones. `ChunkState` separates revisions, dirty passes and the exact lifecycle transition table. |
| Inventory and crafting | `ws::gameplay::Inventory` | Fixed `std::array` storage and template item types; crafting is transactional and allocation-free. Item stacks carry wear; tools are unstackable. |
| Tool capabilities and mining | `ws::gameplay::ToolCapability`, `MiningSession` | Pure constexpr dig calculation (hardness, group, level, speed); held-button state machine with completion latch and crack-stage mapping. No allocation or dispatch. |
| Procedural fields | `ws::math::noise` | Inline deterministic hash, value noise and FBM helpers. Terrain parameters remain game-owned. |
| Frustum extraction / AABB culling | `ws::math::culling` | Inline plane math and support-vertex tests; no renderer dependency. |
| Menu, hotbar and settings geometry | `ws::ui::layout` | `constexpr` layouts and half-open hit tests; no input polling or drawing in the policy layer. |
| Clock conversion | `ws::core::time` | Inline steady-clock duration conversion. |
| Early-reflection DSP | `ws::audio::EarlyReflectionProfile` | Fixed maximum of eight taps, caller-owned PCM buffers, no heap allocation or audio-device dependency in the mixer. |
| Transient processed sounds | `AudioEngine::play(SoundDesc)` | Copies PCM to an owned backend buffer; transient buffers are recycled after warm-up. |

## Kept in the app intentionally

`Block`, `Item`, `Tool`, the `BlockDef`/`ToolDef` tables, the recipe book, terrain/biome parameters, river/cave/ore/tree rules, material reflectivity mapping, atlas manifest and PNG assets (tile + crack-stage), greedy mesh policy for that atlas, chunk render ordering, scene light, camera coordinate transform, HUD (mining progress, durability bars), pause/settings/inventory state, and scripted voxel benchmark phases remain under `apps/voxel_game`. They define this game's content and presentation rather than general-purpose services.

The sound adapter (`voxel_audio.hpp`) is deliberately the boundary between the two layers: it samples nearby voxel geometry and turns the results into generic reflection taps. `ws::audio` never includes or knows about `World` or `Block`.

## Performance constraints

- No `std::function`, virtual interface, runtime plugin dispatch, or per-cell heap allocation was introduced into the movement, storage, inventory, layout, noise, frustum, or PCM-mixing paths.
- Templates and inline helpers preserve compile-time specialization. The controller remains an ordinary direct method call.
- Terrain generation iterates chunk-first, obtains one span per chunk, and writes in the same chunk-major cell order used by meshing.
- Geometry probes and PCM reflection mixing run only when a block sound is played, not on every render frame. Listener updates remain in the existing audio update path.
- Frustum visibility is computed once per chunk per frame and reused by every material mesh belonging to that chunk.
- Chunk meshing classifies exposed faces and tile IDs in one voxel traversal; greedy sweeps consume the cached face/tile data without rechecking neighbors or rescanning by block type.
- This is a structural performance design, not a measured benchmark claim. Build, test, and FPS comparison are still required on the target machine.

## RGBA terrain import

The app owns the adapter between `ws::rgba_terrain_core`'s generic
voxel IDs and this game's `Block`/`Biome` vocabulary in
`terrain_mapping.hpp`. Normal Play does not use the PNG importer: it samples
a finite 4096×4096 plan directly into owned chunks, with one app-owned
translation between signed game X/Z `[-2048,2047]` and nonnegative plan
coordinates. Production chunks are `-128..127` on X/Z; the finite admission
predicate refuses partial chunks at the boundary. Generic storage remains
sparse and has no fixed extent; the limit belongs to this sampler policy.
Larger globally eroded worlds require cached regional flow graphs.

`terrain_world_io.cpp` owns the optional centered 256×256 preview under
`worlds/generated-world/` and writes its RGBA v2 PNG + metadata pair. The
preview is at sampler origin `(1920,1920)` (signed game `(-128,-128)`) and
uses the same plan and hydrology as gameplay. The reusable terrain library does not
depend on the game.

The import preflights dimensions, voxel kinds, supported material IDs, biome
IDs, full/empty density and column-consistent feature metadata before clearing the world. Generic
material IDs are explicitly mapped in `terrain_import.cpp`; biome and feature
flags are retained in per-column metadata, not discarded or misrepresented as
block types. The renderer remains unchanged and consumes the same World API.


To load a data-map world at startup, set the two authoritative inputs
before launching `voxel_game`:

```powershell
$env:WS_VOXEL_TERRAIN_PNG = "C:\terrain\terrain.png"
$env:WS_VOXEL_TERRAIN_META = "C:\terrain\terrain.rgba-terrain"
```

The app decodes the PNG, reconstructs the voxel volume from its pixels and
metadata, and imports that in-memory volume directly. No persisted voxel file
is required. With none of the terrain variables set, the title screen's
seed-driven direct production streamer is used.

An optional persisted voxel artifact can be checked against a fresh
reconstruction for debugging or regression validation:

```powershell
$env:WS_VOXEL_TERRAIN_VOXELS = "C:\terrain\terrain.rgba-voxels"
```

When supplied alongside PNG and metadata, the artifact is validated field by
field but is never used as the source of the imported world.


The adapter's headless acceptance suite is `test_voxel_terrain_import`. It
covers material/biome mapping, feature metadata retention, water and air,
chunk-edge coordinates, and failure atomicity for unsupported materials,
inconsistent columns and partial density.
