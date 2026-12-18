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
| `accessibility.hpp`, `captions.hpp` | shared logical-UI transforms, reduced-motion presentation and the bounded positional-caption queue |
| `settings_menu.hpp` | constrained settings mutation, visible-row scrolling and keyboard focus semantics |
| `localization.hpp`, `item_localization.hpp`, `res/values*/strings.xml` | generated UTF-8 EN/PT-BR resources, English fallback, safe positional formatting and item-name presentation |
| `localized_font.hpp/.cpp` | the existing r2d font plus an OS fallback face; eager preparation of the shipped string set through lazy glyph baking |
| `ui_theme.hpp` | app-owned Slate & Moss paint helpers, ASCII pixel-art headings/icons, real-font heading fallback and UTF-8-safe ellipsizing |
| `world_loader.hpp/.cpp` | the title screen's seed lifecycle: async production-sampler pre-warm and safe-spawn selection, optional PNG previews and the env-var terrain import |
| `persistence/world_manifest.*` | stable world IDs, validated display names/relative paths, atomic JSON catalog and recorded-file-only deletion |
| `persistence/world_browser.*` | serialized create/import/rename/delete/mark-played jobs, worker-side native confirmation and owned world-list snapshots for the owner thread |
| `production_terrain.hpp/.cpp` | pure sampled-halo → six-pass → owned-chunk generation, deterministic feature sites, finite-plan admission and the signed-game/plan coordinate boundary |
| `production_spawn.hpp/.cpp` | deterministic safe-column search over final generated chunks before World residency, plus the plan-clipped 3×3 entry-collision neighborhood |
| `production_content.hpp` | compiled ore and decoration rule tables, biome/support masks and the feature-halo derivation |
| `chunk_layout.hpp` | the selected 16×64×16 section dimensions, 128-block world height, signed vertical addressing and section-major column indexing |
| `chunk_mesher.hpp` | renderer-independent greedy meshing of a section and its one-cell halo on all three axes |
| `voxel_packing.hpp` | exact owner-thread conversion of section CPU vertices to the packed 12-byte r3d format, rejecting lossy positions, UVs or normals |
| `chunk_streamer.hpp/.cpp` | owner-thread request admission, distance priorities, cancellation, bounded Result adoption and farthest-first eviction; generation itself is an immutable-input `ws::jobs` task |
| `audio_bridge.hpp/.cpp` | the session's sound events to the device (early reflections through `voxel_audio.hpp`) |

The headless session suite (`test_voxel_session`) drives the gameplay
session by scripted intents with no window or GPU.
`terrain_world_io.cpp` owns optional RGBA v2 preview generation and the
bounded PNG import adapter. Both optional export and production Play create
the same finite production sampler. Play pre-warms hydrology on a background
future without producing files; the same preparation future selects a safe
spawn from final generated content before any World residency is required.
`ProductionTerrainGenerator` workers sample a 16×16 chunk and its derived
seven-cell halo, run the staged pipeline and return owned chunks. Only the
owner thread adopts chunks, requests meshes and uploads
them. No renderer or world-storage object is accessed by a worker. PNG import
remains an explicit bounded developer path and does a full-world replacement;
normal Play does not call it or synchronously rebuild all meshes.

The voxel world's ownership boundary is CPU-only: `World` owns a sparse
`ws::world::ChunkDirectory<Chunk>` and builds renderer-independent CPU mesh
snapshots. A directory entry is one horizontal 16×16 column with dense,
section-major storage for world Y=0..127: lower section first, then upper.
Generation, eventual saving and eviction stay column-granular, so T2.5 did not
change the public horizontal `ws::world::ChunkCoord` API. Block lookup and mesh
snapshots use the app-private signed `SectionCoord` and floor division. The
one-cell snapshot halo includes the real neighboring vertical section, avoiding
false internal faces at Y=63/64.

`ChunkState` carries the generic lifecycle; `ChunkStreamer` and `VoxelRenderer`
advance it only on the owner thread. Generation and meshing run on the same
`ws::jobs::JobSystem`, with immutable inputs, distance priorities, cooperative
cancellation and returned Results. `AsyncChunkMesher` job identity is a section
address. Per-column `mesh_dirty_sections` and `meshing_sections` masks let the
lower and upper jobs run and settle independently; the column remains `meshing`
until neither has a running job, then any still-dirty section returns it to
`dirty`. Stale results cannot replace a newly edited section. A vertical edit
at a section boundary also queues the neighboring section.

`VoxelRenderer` owns GPU handles and performs upload/destruction/draw work on
the render thread. Replacement matches `(cx,cy,cz)` and retains the other
section's complete meshes until its own replacement succeeds. Frustum bounds
and alpha ordering include section Y. Whole-column unload first cancels and
reclaims both sections' jobs before dropping their CPU/GPU payloads; unsaved
columns and columns in `saving` are retained.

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
- Frustum visibility is computed once per vertical section per frame and reused by every material mesh belonging to that section.
- Chunk meshing classifies exposed faces and tile IDs in one voxel traversal; greedy sweeps consume the cached face/tile data without rechecking neighbors or rescanning by block type.
- This is a structural performance design, not a measured benchmark claim. Build, test, and FPS comparison are still required on the target machine.

## D5 — measured chunk layout (T2.5)

`voxel_chunk_layout_bench` partitions one production-derived 64×64×128 source
(524,288 block cells, seed `0xC0FFEE`) with every candidate layout. It reuses
the production mesher and a fixed camera derived from the sampled surface. Four
rotated Release rounds prevent one layout from always inheriting a cold cache.
All layouts emitted surface area **18,745**, proving that the comparison did
not trade away geometry. Medians over those four runs:

| Layout (X×Y×Z) | Sections | Resident bytes | Generation ms | Total mesh ms | Worst section mesh ms | CPU staging ms | Upload bytes | Vertices / indices | Draws (total / visible) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 16×16×16 | 128 | 537,600 | 5.546 | 92.734 | 2.618 | 0.503 | 835,544 | 21,988 / 32,982 | 121 / 71 |
| 16×32×16 | 64 | 535,040 | 5.887 | 92.837 | 3.840 | 0.456 | 833,568 | 21,936 / 32,904 | 99 / 60 |
| **16×64×16** | **32** | **533,760** | **5.572** | **95.154** | **5.270** | **0.452** | **833,264** | **21,928 / 32,892** | **79 / 48** |
| 16×128×16 | 16 | 533,120 | 5.572 | 99.452 | 8.472 | 0.442 | 833,264 | 21,928 / 32,892 | 79 / 48 |

CPU visibility submission-loop p50/p95/p99 medians were respectively
0.00755/0.00840/0.01030 ms (16³), 0.00435/0.00445/0.00540 ms (32 high),
0.00210/0.00215/0.00245 ms (64 high), and 0.00130/0.00130/0.00240 ms (128
high). These are **not frame-time percentiles**. `Generation` is common-source
section-storage construction, not another measurement of shared sampler work;
`staging` is CPU upload preparation, not GPU transfer/completion. Resident
bytes count this harness's CPU records/block capacities and column metadata,
not allocator overhead or GPU allocations.

D5 therefore selects **128-high columns with two 16×64×16 sections**. It ties
the 128-high monolith's 48 visible draws while reducing median worst-section
meshing from 8.472 to 5.270 ms, and avoids remeshing the entire 128-high column
for an upper edit. It costs only 640 more resident bytes than the monolith in
this sample. The smaller layouts reduce individual job time further but pay in
records, draws and submission work. Production terrain's maximum sampled
height remains 56; the additional height is headroom, not raised terrain.
T2.6 subsequently introduced generator version 2 and content version 1 for the
staged pipeline. That identity prepares Phase 3 persistence policy; it does not
claim that a save migration already exists.

The separate T0.3 fixed-camera regression was repeated three times in Release
at distance 64 on the Radeon R7 200 reference. Median startup meshing rose from
1,065.41 to 1,879.88 ms as two section snapshots/jobs replaced one per column;
upload bytes (10,590,144), visible chunks (34), visible draws (167), triangles
(16,252) and GPU p50/p95/p99 (0.882/0.888/0.892 ms) were unchanged. Median
update p50/p95/p99 was 0.302/0.568/1.504 ms and wall p50/p95/p99 was
1.132/2.647/4.030 ms, versus the older capture's 0.241/0.574/1.010 and
1.175/2.856/5.258 ms. This legacy 64-high benchmark scene is not the production
terrain comparison and the old GPU is not target acceptance. The declared
1080p target-GPU p95/p99 and streaming-hitch gates remain open.

## Measured voxel rendering baseline (T4.1)

The T4.1 profile leaves the renderer, mesher, streaming and upload paths
unchanged. `benchmarks/capture_scale.ps1` runs the existing fixed-seed,
fixed-camera compatibility scene and externally samples process memory;
`summarize_scale.py` derives JSON from stdout/stderr and the memory CSV only.
The source revision is `8d5b1d774801c96df649d086fb6c463035b14e9c`, built in
Release. Three runs per distance requested 1920×1080 and actually rendered at
1920×1061, with shadows off and immediate present.

| Distance / capture | Settled tail | Draws | Mesh records | Triangles | Update p95 | Wall p95 | GPU p95 | Peak private |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| 128 / 23 s | yes | 649 | 1,736 | 58,014 | 1.291 ms | 4.040 ms | 2.502 ms | 235.285 MiB |
| 256 / 23 s | yes | 2,218 | 6,612 | 178,060 | 3.661 ms | 5.771 ms | 3.448 ms | 362.586 MiB |
| 512 / 23 s | no | 6,998 | 12,333 | 597,628 | 13.477 ms | 17.737 ms | 5.826 ms | 666.109 MiB |
| 512 / 83 s | yes | 7,988 | 25,815 | 682,388 | 13.583 ms | 18.721 ms | 6.587 ms | 870.117 MiB |

The standard 512 rows integrated two mesh results per frame throughout the
20-second measurement. The extended runs reached zero mesh/upload work at
measured second 59; their last 20 seconds are the steady long-distance
reference. They uploaded 147,198,016 bytes and 3,873,632 vertices / 5,810,448
indices in the measured window, excluding startup and warm-up. Common startup
was 10,590,144 bytes. Upload timing is CPU conversion/staging plus create-mesh
submission; draw timing is CPU recording/submission. Vulkan timestamps cover
the completed renderer command buffer, not separate opaque/cutout/liquid/HUD
passes. Process memory is not a dedicated VRAM measurement.

The measured top costs are owner-thread update, fragmented tile-mesh draws and
streaming mesh/upload volume. Settled 512 mean update/draw submission over the
last five seconds was 11.993/3.186 ms and GPU mean was 6.530 ms. These numbers
motivate the subsequent rendering tasks but are not an optimization claim.
The complete per-run values, derived visible vertices/indices, noise ranges and
capture anomalies are in `benchmark-results/voxel-t41/README.md` and its JSON
summaries. The target is 1080p/60 FPS on a 2020-or-newer 6 GB GTX 1660 /
RX 5600-class GPU. The Radeon R7 200/i3-9100F results are regression evidence
only; target frame-time, hitch and memory acceptance remains open.

## Packed voxel meshes (T4.2)

Terrain retains its renderer-independent `CpuMeshData` on workers. On the owner
thread, `voxel_packing.hpp` converts it to r3d's 12-byte `VoxelVertex`: three
`u16` section-local positions, two `u8` integer UV repeats, and byte tile,
face, AO and reserved-light fields. Indices remain 32-bit and pass through
unchanged, including the mesher's existing winding. AO is initialized to 3
(unoccluded) and light to zero; neither is shaded until its later task.

The mesher's `game_to_render(x,y,z) = (x,-y,-z)` mapping gives a section the
minimum render-space corner `(16cx,-64cy-64,-16cz-16)`, returned by the shared
`section_render_min` helper. Packing uses `local = input - minimum` on every
axis, and the draw transform translates by that same minimum; the shaders,
bounding spheres and culling therefore all use the ordinary `origin + local`
placement rule without another reflection. Every position and UV must be finite,
integral and representable; normals must be exactly one signed unit axis. A
lossy value rejects the whole replacement. Actual-mesher tests pack every tile
of a production chunk, restore every packed position with the shader's exact
arithmetic, and pin face/tile/UV/winding values.

`pack_voxel_mesh` returns a temporary `VoxelMeshData`; the renderer copies its
vertices into retained upload staging and moves its indices there. This is not
a zero-temporary-allocation conversion. Upload accounting uses
`12 * vertices + 4 * indices`. All tile meshes for a vertical section must pack
and create successfully before the previous complete section is destroyed.
Buffers remain host-visible with one allocation per section/tile mesh; T4.2
adds no render-class batching, device-local staging or suballocation.

The public `VoxelMesh` handle and generic `Mesh` handle are distinct types, and
registry entries and recorded commands carry an explicit `MeshFormat`. They
share generation-counted slot ownership, but wrong-family destruction and draws
are rejected. Generic `Vertex3D` remains 32 bytes and generic callers, including
crack/target overlays, retain their original API and pipelines. Packed and
generic commands share bounds, material/light behavior, main/no-depth-write and
shadow variants, and `(layer,camera_epoch)` replay.

The packed Vulkan input still has a 12-byte stride but only two attributes:
location 0 is `R16G16B16A16_UINT` (position XYZ plus both UV bytes in W), and
location 1 is `R8G8B8A8_UINT` (tile/face/AO/light). `voxel.vert` decodes the UV
bytes and reconstructs the six axis normals; `voxel_shadow.vert` consumes the
same first attribute and ignores W. The four-component first attribute avoids
the old-AMD three-component 16-bit pipeline-creation crash found during live
verification. Both main stages share `mesh.frag`. The packed shadow pipeline is
created on the first frame that actually contains a packed caster, not during
shadows-off startup; one failed attempt disables only packed shadows for that
resource lifetime. This deferral followed recurring `VK_ERROR_DEVICE_LOST`
failures at packed-shadow compilation on the old-AMD reference driver, so it is
a startup avoidance measure, not evidence that shadow-enabled rendering is
accepted on that driver. Generated SPIR-V is committed through
`tools/compile_shaders.ps1`; normal builds run no shader compiler.

Programmatic GPU readback now guards the coordinate contract. Three Windows
Vulkan cases execute 76 assertions on the reference device: packed and generic
cubes match byte-for-byte at UV repeats 1, 2, 16, 64 and 255; actual world chunk
geometry matches byte-for-byte with the application's culling and opaque /
far-to-near-alpha order; and the application frame has a valid terrain horizon
and the expected displacement after a ten-degree turn. Generic comparison meshes
contain world-space positions and use identity transforms, while packed meshes
contain section-local positions and use `section_render_min`. The original
high-edge Y/Z packing subtracted coordinates that the shader then added, and the
old CPU restoration test accidentally encoded that same disagreement; the shared
minimum-corner helper and shader-arithmetic regression now prevent that drift.
These 320×240 legacy-world checks do not certify packed shadows, the production
streamer, another texture tier or the declared target GPU. The Khronos validation
layer is unavailable on this host, so its absence of messages is not validation
evidence.

The matching T4.1/T4.2 Release protocol recorded twelve accepted captures from
one corrected T4.2 executable. At settled extended 512, identical-topology
upload bytes fell from a 147,439,848-byte generic equivalent to 69,839,928 packed
bytes, saving 77,599,920 bytes (52.63%); peak private process memory fell from
870.117 to 719.391 MiB while median draws stayed at 7,988. Update/wall/GPU p95
changed from 13.583/18.721/6.587 to 14.007/19.138/6.954 ms. The 5.57% GPU p95
regression exceeds the tight same-build noise band and remains a documented
reference-host cost of the packed path. The still-streaming standard 512 update
and wall p95 both rose 6.84%, with different mesh-integration progress, so they
are retained as transient regressions rather than settled comparisons. Startup
bytes fell from 10,590,144 to 5,016,384, but conversion did not reduce every CPU
timing: extended mean upload time rose from 0.434 to 0.510 ms/frame and settled
mean draw submission from 3.186 to 3.409 ms. Full p50/p95/p99, raw runs, memory,
noise bands and anomalies are in `benchmark-results/voxel-t42/`; no target-GPU
acceptance is inferred.

## Render-class meshes and atlas sampling (T4.3)

`CpuMeshData` now belongs to one renderer-independent `RenderClass`: opaque,
cutout or liquid. Water is liquid; glass, leaves and ice are cutout; ordinary
solid terrain is opaque. The owning block classifies each exposed face. Greedy
masks are keyed by `(render class, tile)`, so different materials never merge
into one quad, and each emitted `CpuMeshVertex` and packed `VoxelVertex` retains
its exact tile. The mesher returns three class-indexed outputs, including empty
classes; world/upload ownership retains only nonempty classes. One section
therefore owns at most three terrain meshes. All of them must pack and create
before the previous complete section is replaced. At this stage buffers remain
host-visible, one allocation per mesh; T4.4 below replaces that storage without
changing the class/atlas contract.

The combined embedded sheet has 16 columns of 64-pixel source tiles, a
four-pixel replicated gutter on every side, 72×72 cells and a 1152×144 extent
for 25 tiles. Individual embedded tiles remain for HUD icons and reference
draws. `MeshMaterial::voxel_atlas` carries columns, mip-zero tile pixels and
gutter through recorded commands into `MeshPush`; zero metadata preserves the
old standalone-texture path. The voxel vertex stage forwards the tile as a flat
integer. Shared `mesh.frag` source supplies both ordinary generic variants and
`WS_VOXEL_ATLAS` packed variants, with chunked and bindless descriptors.

The atlas shader calculates LOD from the continuous, unwrapped UVs scaled into
atlas dimensions, clamps it to `floor(log2(gutter))` (level 2 for the game's
four-pixel gutter), then uses explicit-LOD sampling at the selected wrapped
cell. This avoids derivative spikes from wrapping greedy UVs and prevents high
mips from crossing cell gutters. The generic standalone reference can opt into
only the same gutter-derived LOD ceiling. Other generic draws retain automatic
LOD. Cutout and liquid passes depth-test without writing depth; opaque geometry
writes depth and is the only terrain shadow caster because the shadow pass has
no alpha test. Cutout precedes liquid, and both are stably ordered far-to-near
with section-coordinate, mesh-ID and source-index tie-breakers. This remains
explicit painter's ordering, not order-independent transparency.

Direct CPU verification executes 78 cases / 581,408 assertions, including exact
per-vertex tiles, mixed classes, cutout occlusion, empty classes, real-mesher
geometry/winding and the actual total-order alpha helper. Direct Windows GPU
verification runs four cases with no device skips: 1,204 bindless assertions
and 1,208 genuinely forced chunked assertions. Repeated-UV packed/generic cubes
remain byte-exact. One mixed-tile atlas mesh matches six standalone-tile draws
byte-for-byte at UV repeats 1, 2 and 16 in both tiers. Real-world readback has
42 differing bytes, maximum channel delta 1, from normalized atlas-address
rounding; its assertion is specifically `delta <= 1`, not a general visual
threshold. Application-frame assertions pin class uniqueness, at most three
terrain draws per visible section, the horizon and turn direction. The
`WS_VOXEL_GPU_FORCE_CHUNKED=1` run fails rather than silently accepting the
host's default bindless tier. No images were inspected; Khronos validation,
packed shadows, the production streamer and declared-target acceptance remain
open as in T4.2.

Twelve accepted Release captures from the final executable compare against the
matching T4.2 protocol. Settled 512 draws fall from 7,988 to 2,740 (-65.70%),
2.07 per visible section, and mesh records from 25,823 to 8,792. Update/wall p95
improves from 14.007/19.138 to 12.322/14.476 ms (-12.03%/-24.36%), tail draw
submission falls 37.52%, and GPU p95 is effectively unchanged at 6.954 -> 6.972
ms (+0.26%). Peak private process memory falls from 719.391 to 711.180 MiB;
packed same-topology upload savings remain the T4.2 52.63% benefit rather than
a new class-batching byte reduction.

This is not a uniform timing win. Settled 128 update/wall/GPU p95 regresses
10.04%/16.18%/52.89%, and settled 256 regresses 122.11%/73.20%/37.23%. The
small/medium GPU ranges are tightly above T4.2. Added atlas cell/LOD fragment
work is consistent with a small-scene cost that batching offsets at long
distance, but the whole-command-buffer timestamps do not prove that cause. At
256, the settled tail has no mesh/upload work and draw submission improves, so
its update-tail regression remains unresolved rather than being attributed to
the mesher. Standard 512 also retains a 14.17% GPU p95 regression, but it is a
different transient workload: T4.3 integrates 20.18% more mesh jobs and reaches
16.48% more final triangles in 23 seconds. The settled comparison above is the
steady-state result. Full p50/p95/p99, ranges, uploads, memory and the rejected
incomplete extended launch are in `benchmark-results/voxel-t43/`; declared-target
acceptance remains open.

## Device-local mesh storage and upload admission (T4.4)

`ws::gfx::BufferDesc` now has a defaulted trailing memory profile. Existing
`{size, usage}` callers retain sequential-write, persistently mapped host
buffers; `device_local` requests VMA auto placement with an explicit
device-local requirement. The Vulkan-free `ws::gfx::BufferArena` owns large
device-local vertex/index blocks (16 MiB by default), a ring of four 1 MiB host
staging buffers, command buffers and fences. A mesh payload is one stable
allocation ID with a shared buffer handle, payload byte offset and size;
vertices and indices are copied as consecutive parts. Both 32-byte generic and
12-byte packed vertex runs preserve four-byte index alignment. Ordinary writes
flush staging and submit transfer copies on the render queue; subsequent draws
on that queue need no CPU wait for copy completion. A staging slot is reused
only after its fence, with a wait only when every slot is pending. Oversized
uploads grow retained staging after the old fence completes.

The private pure suballocator uses deterministic aligned first-fit and adjacent
coalescing. Compaction plans are overflow-checked. It relocates a sufficiently
reclaimable block into a FRESH block rather than packing in place over ranges
recorded frames may still reference. Device-to-device copies have explicit
transfer-write/vertex-index-read to transfer-read dependencies, then
transfer-write to vertex/index-read dependencies; queue order alone is not
treated as a memory dependency. Failed compaction leaves the old allocations
live and output vectors empty. A free tail is not fragmentation in the only
block, but becomes reclaimable storage when another block exists.

Each r3d `MeshEntry` retains its stable allocation ID, while recorded commands
snapshot buffer, vertex-offset and index-offset values. Main and shadow passes
bind the vertex run at its byte offset and the index buffer at its separate
offset, so mesh-local indices need no draw vertex offset. Destroy queues only
the suballocation for `frame_index + kMaxFramesInFlight + 1`. Compaction runs
after a due release when that queue is empty, updates live command/entry
offsets and puts the old whole buffer on a separate retirement queue. Idle
frames do not scan all blocks for compaction. Internal test-only seams configure
small arenas before init, inspect counters, force compaction and inject an
upload-boundary failure; they are not installed public API.

The app keeps mesh-job admission separate from upload admission.
`MeshUploadBudget` defaults to 1 MiB per update, 4 MiB maximum carry and eight
completed results per update. Carry and consumed-byte arithmetic saturate. One
oversized result is admitted if it is the first result of an update, preventing
starvation, and then exhausts that update's byte allowance. Stale results cost
an integration slot but zero upload bytes. An idle update accumulates only its
bounded allowance and performs no upload. `AsyncChunkMesher` caches terminal
results in its existing address-keyed entries: a valid result stays ready until
taken; failed/cancelled/stale results are consumed; a same-address request
invalidates the cache and retains class vectors as scratch. An unadmitted
result therefore creates no second unbounded app queue and no `ws::jobs` API
change.

All nonempty replacement classes are packed and created into renderer scratch
before the old section is touched. Any packing or creation failure destroys
only that partial replacement. Only after every class succeeds are old meshes
destroyed and the new vector committed. A real-GPU test forces the second class
to fail at the actual `Renderer2D::upload_mesh` boundary, checks every old
handle and vector position, then disables injection and proves a complete retry
retires those handles. This is deterministic replacement-path coverage, not a
claim to force actual VMA allocation exhaustion.

Headless verification is 22 gfx cases / 162 assertions, 29 UI mesh cases /
4,356 assertions and 82 voxel cases / 581,457 assertions. Real Vulkan coverage
runs 13 UI mesh cases / 389 assertions, then five voxel cases / 3,859 default
bindless and 3,864 genuinely forced chunked assertions, with no device skips.
The UI cases prove multi-block growth, staged nonzero offsets, pixel readback,
relocation of shadow bindings, retirement/compaction and zero idle uploads.
The app failure case preserves and then replaces the complete section. Khronos
validation is unavailable on the AMD reference host; no validation-layer
clearance or image inspection is claimed.

Twelve accepted Release captures compare T4.4 with T4.3. Settled 512 retains
2,740 draws, 1,323 visible sections and 8,792 mesh records. GPU p95 is
6.972 -> 6.990 ms (+0.26%), but update/wall p95 is 12.322 -> 17.522 ms
(+42.20%) and 14.476 -> 19.496 ms (+34.68%). Settled 128 update/wall p95
regresses 48.28%/21.75%; settled 256 improves 19.97%/6.09%, with wide run
ranges and increased p99. Standard 512 update/wall p95 regresses
30.96%/24.43%, while its geometry and streaming progress differ and it never
settles. Startup upload time rises at every distance and settled peak private
process memory rises 4.46%; 128 falls 13.83% while 256 rises 31.20%. Process
private bytes are not dedicated VRAM.

The existing per-second counters do not separate per-mesh copy submission,
fence acquisition and automatic compaction, and whole-command-buffer GPU
timestamps cannot attribute CPU costs. These regressions are therefore recorded
without a speculative cause. The complete p50/p95/p99, ranges, uploads, memory
and reproduction protocol are in `benchmark-results/voxel-t44/`; declared-target
frame/hitch and external acceptance remain open.

## Four-corner AO and light-aware mesh keys (T4.5)

Every visible source face acquires a four-corner `FaceLighting` signature. On
the exterior plane, each corner probes its two tangent-adjacent side cells and
diagonal cell. `BlockDef::occludes` defines opacity, so glass, leaves, ice and
liquid do not darken a face like opaque blocks. With both sides blocked the
corner is AO0; otherwise AO is `3 - side_u - side_v - diagonal`. The probes
remain on that exterior plane and move at most one cell along either tangent,
so the existing one-cell snapshot halo is sufficient even at a section corner.

The packed vertex layout is unchanged: CPU `ao` and reserved `light` bytes now
survive `pack_voxel_mesh` instead of being replaced by constants. Light remains
zero until Phase 5, but its complete four-corner signature already participates
in merge compatibility. Nonuniform-AO or nonuniform-light source faces stay
1×1 quads: repeating their corner values over a larger rectangle would not be
bilinearly equivalent. Uniform faces merge only when every AO/light corner,
tile and render class matches. Thus an unoccluded flat plane retains its old
greedy geometry, while equal nondefault uniform signatures can still merge.

AO crosses diagonal chunk and vertical-section boundaries. An edit therefore
maps its complete 27-cell neighborhood to unique resident section addresses,
deterministically ordered and deduplicated, rather than dirtying only the owner
and six face-adjacent sections. Unloaded neighbors mesh when loaded. This is a
bounded conservative dependency expansion; world storage and `World::set_block`
remain unchanged.

`voxel.vert` forwards AO in `v_normal_ao.w`, sharing the existing location-0
normal varying; the packed fragment input is `vec4`, while generic meshes keep
their location-0 `vec3` normal. Only packed fragment variants consume AO,
multiplying albedo lighting by `0.45 + 0.55 * AO/3`; AO3 is unchanged, AO0
retains 45%, and the highlight remains added separately. Generic meshes use
AO1-equivalent behavior, and reserved light is not shaded. Standalone packed
reference tiles can request the same gutter-derived LOD ceiling as the generic
reference without inventing atlas addressing; zero gutter metadata retains
automatic LOD.

Headless coverage is 29 UI mesh cases / 4,356 assertions and 86 voxel cases /
618,020 assertions. It includes hand-derived occlusion configurations, negative
section origins and corner halos, exact flat-plane positions/UVs, gradient
splitting, equal nondefault merging, reserved-light keys and diagonal/vertical
edit invalidation. Real Vulkan coverage is 14 UI mesh cases / 447 assertions,
then five application cases / 3,859 default-bindless and 3,864 forced-chunked
assertions, with no device skips. Numeric AO0–AO3 readback agrees within one
channel LSB, light 255 is exactly inert at AO3, and the AO-aware packed
atlas/standalone world comparison differs in 41 bytes by at most one channel
LSB in both tiers. The generic/packed AO3 cube comparison remains byte-exact.
No images were inspected; Khronos validation is unavailable on this host.

Twelve final Release captures retain 2,740 settled-512 draws, 1,323 visible
sections and 8,792 mesh records, but AO-preserving quads raise triangles from
682,486 to 1,404,392 (+105.78%) and GPU p95 from 6.990 to 9.528 ms (+36.31%).
Settled 256 update/wall/GPU p95 regresses 29.92%/10.44%/12.35%; transient 512
GPU p95 regresses 33.85%; 128 GPU p95 rises 4.60%. Startup common-region packed
bytes rise 112.07%, CPU meshing 24.16% and settled peak private process memory
73.52% to 1,288.988 MiB. Against T4.1, startup meshing rises 30.31%; the extra
quads nearly offset the packed-format byte saving. Standard 512 remains a
streaming transient, process memory is not VRAM, and none of these results is
declared-target acceptance.

Four extended attempts with a separate location-4 AO varying failed with
`VK_ERROR_DEVICE_LOST`; they are rejected evidence. A clean committed-T4.4
control and a T4.5 build retaining the larger meshes but removing that AO
interface both completed the same current-host workload. Sharing location-0
normal `w` then completed the final captures. This supports an interface-
specific workaround, not a proven driver, TDR, OOM or arena root cause. Exact
metrics, rejected captures and reproduction commands are in
`benchmark-results/voxel-t45/` and
`AGENT_TASKS/reports/2026-12-17-voxel-t45-ao-light-keys/REPORT.md`.

## Measured section occlusion (T4.6)

Per-section frustum culling remains the first visibility pass. In addition,
each immutable meshing snapshot is reduced on its worker to connected
non-occluding components, the six boundary faces each component touches, and
the faces reachable from each entry face. Transparent cells participate like
air. The frame flood starts at the camera section and follows those
face-to-face connections; a solid frontier is visible but cannot propagate.
Different entry faces retain independent visit states because one section-wide
visited bit could suppress a valid path through another component.

The worker scratch is bounded to one 16×64×16 section, with each cell queued
at most once. Frame queue capacity and per-section epochs are retained, with
at most six face entries plus the camera entry per section. An absent or
pending reached neighbor rejects the whole flood and restores every
frustum-visible section. A blocked/nonfinite camera and disabled mode are also
conservative fallbacks; every fallback explicitly clears the preceding
frame's occlusion bits. Automatic mode skips the flood when the camera section
has sky and all four lateral exits. That exposed-surface heuristic avoids a
whole-resident-world traversal where captures show no culling benefit.

Geometry and visibility commit together only after every replacement GPU class
succeeds. Each `ChunkMesh` then links to its stable `std::map`-owned
`SectionVisibility`; vector relocation copies a valid link and the draw loop
needs no metadata lookup. Failed replacements preserve old geometry, metadata
and links. Unload erases mesh records before their metadata nodes. The sealed
benchmark scene keeps the compatibility world resident but seals the camera
in a 3×3×3 room, providing a deterministic enclosed A/B workload. Benchmark
CSV appends policy status, visited and culled-section counters.

CPU tests cover air/solid/transparent sections, straight/bent/disconnected/
vertical tunnels, visible/leaky/enclosed cases, independent entries, solid
frontiers, all fallback policies, retained queue capacity and epoch wrap.
Real-Vulkan tests prove byte-identical sealed off/on output and exact
frustum-only output, draw and visible-section restoration after a reached
neighbor becomes pending, in both descriptor tiers with no device skips.
Khronos validation remains unavailable and no images were inspected.

Three final standard runs per distance and three settled 512 runs per policy
came from one stable-link Release executable. Terrain automatic always reports
`exposed`; sealed automatic reports `complete`, visits one section and submits
one draw / 460 triangles. Standard sealed 128/256 update p95 improves
30.67%/66.67%, wall p95 54.90%/62.77% and GPU p95 49.62%/60.99% against
occlusion-off. Transient sealed 512 retains update p95 +9.21% and update/wall
p99 +41.51%/+40.75%, while GPU p95 improves 47.45%. Standard 512 remains a
streaming transient, not an equal-completed-work comparison.

Settled sealed automatic culls 1,340 frustum-visible sections. Its update p95
improves only 4.17%, wall p95 improves 9.38% and GPU p95 58.16%; last-five-
second update/wall/draw/GPU means improve 24.50%/32.36%/63.79%/78.28%. Wide
per-run CPU ranges and the settled update p99 +3.18% remain visible in the
evidence. Terrain is not a culling win: standard update/wall p95 regress
115.43%/24.70% at 128, 53.35%/42.89% at 256 and 31.24%/27.60% at transient
512. Settled terrain update/wall p95 regress 15.86%/14.92%, with update/wall
p99 +62.48%/+60.62% and GPU p95 +0.46%. Worker-inclusive settled startup
meshing rises 29.04%. Every p95/p99 delta and run range is recorded in
`benchmark-results/voxel-t46/`.

Settled terrain tail draw submission is 2.113 ms against 11.750 ms update;
sealed-auto submits one draw and tail draw submission is 0.874 ms against
10.856 ms update. Draw submission is not the remaining top cost in the
decisive enclosed capture, so no indirect-draw API was added. Two rejected
extended attempts ended in `VkResult -4`; accepted retries completed, and no
root cause is inferred. Declared-target, native, moving/edit, per-pass,
long-soak and device-matrix acceptance remain open. Full reproduction and
rejected-capture details are in `benchmark-results/voxel-t46/README.md` and
`AGENT_TASKS/reports/2026-12-18-voxel-t46-measured-culling/REPORT.md`.

## Staged, versioned production generation (T2.6)

`ProductionTerrainGenerator` validates one typed sample and collapses it into a
per-column field: surface height/block, highest source-water cell, biome and
feature flags. The requested 16×16 region carries a seven-cell halo (30×30
total), clipped only at the finite plan boundary. The halo is not a fixed
content constant: `production_content.hpp` derives it from each feature's
horizontal radius **plus** its support radius, with a minimum of one for surface
slope. The sum matters for an off-chunk anchor whose geometry reaches the result
chunk while its support footprint reaches still farther.

Six ordered, pure passes consume that cache: sampled terrain/climate → biome
surface → caves → ores → decorations/structures → fluid fill. Cave and ore
fields use global coordinates. Ores replace only their declared host. Fluid
fill runs last and replaces only air, so water cannot erase decoration solids.
Cancellation is polled between sampling and pass/column boundaries. Initial
generation sets mesh work but never save-dirty state.

Ore rows encode host, Y range, scarcity, shape, field scales and seed offset.
Decoration rows encode region size, density, biome/support rules and geometry
radii. Trees, ruins and villages use deterministic region-seeded anchors sorted
by global z/x/rule. Trunks, floors and support posts are complete primary sweeps
before crowns, walls and roofs. Every feature write is clipped to the result
chunk; neighboring jobs independently regenerate the same shared site rather
than mutating each other. `feature_sites()` exposes the same accepted, ordered
sites to headless acceptance and the spawn probe.

Every generated chunk carries **generator version 2 / content version 1**.
Algorithm or shape changes advance the former; compiled ore/decoration changes
advance the latter. Preview `maps.json` and `.rgba-terrain` metadata emit both.
The generic metadata parser validates the app-owned content version without
adding game policy to `TerrainMetadata`. Phase 3 still owns read-only/migration
policy; no persistent chunk compatibility is claimed yet.

`voxel_production_terrain_bench` measures cumulative pass latency separately
from byte comparisons over a fixed signed 3×3 area, seed `0xC0FFEE`. These are
worker CPU timings, not frame-time or target-GPU acceptance. The current host's
`Release` CMake cache supplies no `/O2` or `NDEBUG` flags, so its measurements
are configuration-labelled regression data, not optimized-build claims; the
T2.6 report records the exact flags and results. The full Phase 2 walking,
memory, spawn/boundary and target-frame-time gates remain open.

### Determinism acceptance (T2.7)

A signed 5×5 production area is canonicalized from a cold sampler, then compared
against an independently pre-warmed sampler and real copied samplers. Twenty
seeded request shuffles run at each of 1, 2, 4 and default `ws::jobs` worker
counts. Owner-thread drains integrate 2,000 matrix Results in actual completion
order into the ordered address map; completion order never becomes feature or
iteration order. Blocks (including structures), column metadata, mesh masks,
versions and pure-generation lifecycle/revision/dirty state are identical.
Cancellation followed by retry also restores the canonical chunk. Actual
`World` eviction/reload regenerates identical content; its expected transition
to resident mesh-dirty state is checked separately from pure worker output.

### Safe entry, finite boundaries and walking evidence (T2.8)

`find_production_spawn()` searches generated chunks in deterministic rings,
but does not insert them into `World`. A candidate scans from open sky to the
first occupied cell, rejects water and non-colliding support, and requires
three supporting cells plus two empty body cells. It also rejects the accepted
feature-site footprints expanded by one cell for player width. Candidates are
ordered by squared distance from the requested origin, then z and x. This
checks final cave/decoration/fluid output rather than guessing safety from a
height map. Cancellation and generation failures retain their `Result` error.

Entry waits for the plan-clipped 3×3 chunk neighborhood around the selected
column; corners therefore require four chunks and edges six rather than an
impossible nine. The loading screen reports resident, in-flight and failed
counts. `GameplaySession::spawn_at()` validates the resident support and body
cells again before entering Playing. Movement uses a collision-grid occupancy
policy in which unloaded, below-world and out-of-plan cells are solid, with a
one-chunk query halo so `VoxelGrid3D` can probe outside its descriptor.
Interaction rays deliberately use the separate visible-data policy: unloaded
cells still read as air and cannot be mined as invisible walls.

`WS_VOXEL_BENCH_MODE=walk` starts the same production preparation and entry
path at the south plan edge, facing negative Z with forward+jump input. Its
clock advances only on Playing frames, uses unclamped wall time, excludes a
three-second warm-up and retains every measured frame for exact nearest-rank
percentiles. `benchmarks/capture_walk.ps1` also samples process working-set and
private bytes externally; its default local regression duration is 120 seconds.
The production plan's ten-minute acceptance duration remains a separate gate.

The completed 2026-12-09 Radeon R7 200 capture
(`benchmark-results/walk/20261209-164514/`, requested 1920×1080, actual
1920×1061, immediate present) ran for 120.003 seconds, with 117.003 measured
seconds and 26,742 frames. It travelled only 43.195 blocks along negative Z:
the fixed forward+jump route reached a terrain wall and stayed at Z=2003.300
from the ten-second report onward. This is not continuous ten-minute walking.
Residency reached 627 chunks with 627 requests/completions, zero failures,
discards and unloads; maximum observed generation depth was 16 and mesh queue
depth 26. Final generation/mesh queues were empty, with 1,254 tracked and 3,353
GPU section-material meshes. Reported uploads became zero from second 14,
after movement had stopped; the stationary tail must not be presented as
streaming performance.

Whole-run wall p50/p95/p99 was 3.416/8.369/19.596 ms, update
1.727/4.526/9.796 ms and GPU 2.195/2.638/2.761 ms. Maximum wall time was
118.252 ms and 18 frames exceeded 50 ms, so the no-load-stall gate is not met
by this capture. Process memory had 148 samples; across the stationary portion
from capture second 42 onward, working set stayed within
271,704,064..271,945,728 bytes and private bytes within
414,081,024..414,310,400. That is a stationary plateau, not proof of bounded
memory while continuously traversing new terrain. The old Radeon is regression
hardware only. A genuinely moving route, ten-minute/target-GPU execution and
visual seam inspection remain open.

## VXCH chunk persistence (T3.1)

`persistence/chunk_codec.*` owns the CPU-only translation between a `Chunk`
and a versioned byte string. `libs/world/FORMAT.md` is the stable wire contract,
but `ws::world` remains generic and header-only: block/biome meanings and all
file I/O stay in the app. T3.2 supplies region containers below, and T3.3
supplies saved-first worker acquisition and the edited-only revision policy.

The fixed 56-byte VXCH v1 header explicitly encodes little-endian magic,
format/header versions, encoding, signed chunk coordinates, generator/content
versions, the 16×128×16 dimensions, exact block/metadata/whole-payload lengths,
and separate payload/header CRC-32 values. The payload preserves all 32,768
block cells and 256 `(biome, feature_flags)` pairs. Revisions, dirty/lifecycle
state, mesh-job masks, CPU/GPU meshes and rebuildable lighting are deliberately
excluded, so decoding returns default owner state rather than resurrecting jobs.

Palette entries use deterministic first-appearance order. Indices use the
smallest canonical width (one entry = zero bits) and are packed LSB-first across
byte boundaries. The encoder also measures four-byte raw-ID/run-length RLE and
selects it only if its complete payload is strictly smaller; ties retain the
simpler palette. Measured source cases are:

| Content | Palette payload bytes | RLE payload bytes | Selected |
|---|---:|---:|---|
| Uniform air or stone | 513 | 516 | Palette |
| Alternating air/stone | 4,610 | 131,584 | Palette |
| Two 16,384-cell strata | 4,610 | 520 | RLE |

The decoder validates header/version/dimensions/reserved fields, exact bounded
lengths, truncation/trailing bytes and both checksums. It then validates every
palette ID and index or RLE run, plus every biome ID, before constructing the
fixed-size `Chunk`; a second pass fills its owned cells and metadata. Text-only
golden vectors pin exact bytes and negative coordinates. Malformed headers,
noncanonical palettes/RLE, checksum failures, invalid IDs and truncation are
rejection tests here, not the live quarantine/recovery behavior owned by T3.5.

## VXRG region persistence (T3.2)

`persistence/region_store.*` stores up to 1,024 complete VXCH records in one
`r.<region-x>.<region-z>.vxr` file. `ws::world::floor_div/floor_mod` maps signed
chunk coordinates into a 32×32 region and X-fastest slot. A 32-byte header and
1,024 12-byte directory entries encode region identity, absolute record offsets,
record lengths and payload size. Records are contiguous in increasing slot
order, with no gaps, overlaps or trailing bytes. CRC-32 covers the header and
directory with the checksum field zero; each embedded VXCH retains its own two
checksums and must carry the coordinates implied by its slot. Parsing bounds
file/record lengths before decoding a fixed-size chunk.

Every disk operation goes through `ws::settings::FileSystem`; the app adds no
second filesystem or native-I/O path. One writer owns a region path. Saving
encodes the replacement first, removes a stale `.tmp`, reads and validates every
occupied old record, then rebuilds the complete region in deterministic slot
order. Untouched records are copied byte-for-byte. `FileSystem::write` writes a
sibling temporary file and renames it over the destination; short writes or a
failed rename leave the previous valid region unchanged and trigger best-effort
temporary-file cleanup. The fake filesystem exercises these operations and
their failures without creating binary fixtures.

Loading a healthy slot remains possible when a different record is corrupt, but
saving refuses to overwrite any region containing an invalid old record. This
keeps corruption evidence intact rather than silently regenerating it. Live
quarantine and regeneration belong to T3.5. T3.3 owns saved-first adoption and
compatibility rejection; T3.4 connects bounded asynchronous saves below.

## Saved-first acquisition and edit revisions (T3.3)

`chunk_source.hpp` gives the streamer an origin-aware `ChunkLoad` result without
coupling its scheduling to persistence. Existing generation-only callers still
use `reset_generator`; normal production Play installs `SavedChunkSource`
through `reset_source`. Requests, cancellation, bounded integration and late
result rejection are otherwise unchanged. A loaded record and a generated chunk
both arrive as owned worker results, adopt only on the owner thread, owe mesh
work and remain save-clean. Streamer statistics count saved and generated
adoptions separately.

Normal Play selects the managed world's stable-ID path (or an imported
`seed-<seed>` directory) relative to the process working directory and constructs
a `WorldIdentity` from the manifest entry's seed plus generator 2/content 1.
`SavedChunkSource` reads the saved chunk inside the streamer job,
never synchronously in the frame loop. Only `RegionError::not_found` invokes the
production generator. Corruption, truncation, unsupported data, version mismatch
and I/O failure propagate as errors and cannot silently regenerate or overwrite
the save. Both VXCH version fields must match the active identity; there is no
implicit migration and no previous production persistence release to migrate.

The generic `ChunkState::revision` coalesces repeated marks of an already-dirty
flag, so it cannot acknowledge an exact save snapshot. App-owned
`Chunk::edit_revision` therefore advances after every actual `World::set_block`
cell change, including another edit while `kSave` is already set.
`SavedChunkSource::save_chunk` skips save-clean chunks, synchronously writes a
dirty chunk and calls `complete_chunk_save(snapshot_revision)`. That advances
`saved_revision` monotonically and clears `kSave` only when `edit_revision`
still equals the snapshot. A newer edit or a failed write leaves the chunk
unsaved and eviction-protected. Neither counter is serialized; a freshly loaded
clean chunk establishes a new zero-based in-memory baseline.

The synchronous `save_chunk` primitive remains for focused fake-filesystem
tests and exact-revision coverage. T3.4's disk worker uses the const
`save_snapshot` primitive, which validates identity and writes an immutable
chunk without acknowledging owner state. T3.3 established the revision and
saved-first contracts; T3.4 below connects them to normal Play.

## Bounded asynchronous saves and recovery ordering (T3.4)

`persistence/chunk_saver.*` owns a dedicated one-thread `ws::jobs::JobSystem`.
`JobOptions::group` is only a cancellation/wait tag, so disk isolation comes
from this separate pool, not a group label. All `FileSystem`, directory
creation and `ws::platform::Autosave` operations execute in jobs on that
worker. The frame/owner thread only copies immutable snapshots, submits and
collects jobs, integrates owned results and mutates `World`.

Normal Play saves every five seconds, even with clean chunks because pose/time
continue changing, requests a full nonblocking drain on entry to `Paused`, and
performs a blocking `flush()` on orderly shutdown. Shutdown first disables
streamer admission, clears and joins its work, then drains the saver; no
generation or eviction can race the final owner-thread pass. The saver updates
after gameplay/state dispatch so edits from the current frame are included.
Save failures are logged non-fatally; legacy/import generation-only modes
remain unchanged.

A batch owns at most eight immutable chunk snapshots by default. One batch is
outstanding at a time, and a separate default budget integrates at most two
completed chunk outcomes per normal update. Further dirty chunks and completed
outcomes carry into later updates, so admission and owner work are independently
bounded. The snapshot records the exact app-owned `edit_revision`; a successful
completion calls `complete_chunk_save` only for that revision. An edit made
while disk I/O is blocked remains `kSave`-dirty, and stale/missing/newer-baseline
completions cannot clear it.

Where the generic transition table permits, snapshot admission moves
`kDirty`/`kReadyToUpload` to `kSaving`; completion restores `kDirty` when mesh
work remains, otherwise `kResident`. A meshing chunk keeps its meshing lifecycle
while its immutable copy is saved, and `kSave` continues to prevent eviction.
Failures re-mark `kSave` and retain the old saved revision. Ordinary updates do
not immediately spin retrying a failed disk; an explicit flush authorizes an
orderly retry, while periodic retry waits for a later autosave interval.

The complete `saves/seed-<seed>/session.json` is encoded before directory and
recovery-marker operations. Its commit sequence is:

```text
encode complete versioned session
-> ensure world and region directories
-> write recovery content, then its marker
-> atomically commit each chunk snapshot
-> atomically commit session.json only if the whole batch committed
-> owner integrates exact-revision outcomes
-> after all dirty work drains, remove marker then recovery content
```

A partial region batch never advances the session commit, although successful
individual chunks may still be acknowledged. Failed writes preserve the old
region/session files and leave unsaved revisions dirty. A session-only retry
does not rewrite clean regions. Cancellation conservatively leaves chunks dirty
and retains recovery data; it never calls recovery cleanup. Cleanup failure is
reported and the recoverable pair is not falsely discarded.

## Complete player/world sessions (T3.6)

`persistence/session_snapshot.*` owns an immutable, complete owner-to-worker
session value and its version-2 `ws::settings::json` codec. It stores world
name/creation timestamp, seed/generator/content identity, game time, settings,
exact position/velocity/yaw/pitch, selected hotbar slot and all 27 inventory
slots including per-stack tool wear. `ws::settings::Migrations` explicitly
upgrades the identity-only v1 document with defaults and no fabricated pose.
Unknown root, settings, player, position/velocity and per-slot fields survive a
load/save round trip. Newer unsupported versions, identity mismatches,
malformed metadata/settings and noncanonical stacks are hard errors. A
structurally valid but unsafe/nonfinite-after-float-narrowing pose is discarded
without discarding the other progress; live nonfinite values fail encoding.

Initial loading runs on the same dedicated disk worker. Production adopts the
loaded settings/progress and configures streaming before enabling any save.
Saved X/Z selects the streaming focus; the exact pose is restored only after
its collision neighborhood is resident and `Session::restore_player_pose` has
validated both every overlapping chunk's residency and collision clearance.
That explicit residency check is necessary because `VoxelGrid3D` is a local
view: its unloaded-is-solid callback cannot protect an AABB wholly beyond the
grid's extent. A rejected/colliding saved pose permanently switches this entry
to the sampler-selected safe spawn; inventory, hotbar, time and settings still
survive. Pending/rejected/future-version loads cannot be overwritten.

The saver submits a copied `SessionSnapshot`, not worker-visible live state.
An active older batch followed by a changed final snapshot forces a fresh
session commit after the old one drains; an identical final snapshot reuses the
active commit. Exact-revision chunk acknowledgement remains independent.
Headless tests verify all fields, migration/unknown fields/malformed inputs and
edit -> quit -> relaunch through a fresh service, including edited blocks,
bitwise pose, every inventory slot and time. Health/survival state remains a
later task. Native production-process relaunch, forced-process interruption,
visual restoration and one-hour frame-spike acceptance have not been performed.

## Stable world catalog and management (T3.7)

`persistence/world_manifest.*` owns `saves/worlds.json`: positive signed-64-bit
IDs, trimmed display names, save-root-relative paths, seed/generator/content
identity, creation/last-played timestamps and a per-world file inventory. Managed
worlds live at `worlds/<16-digit-id>`, so renaming never renames a directory.
Names are limited to 64 UTF-8 bytes and unique under ASCII case folding; Unicode
case folding is not claimed. Duplicate IDs, names and paths, unsafe separators,
absolute/drive paths and `.`/`..` segments are rejected. Unknown root/entry JSON
fields survive subsequent writes. Missing catalogs start empty; malformed or
newer files preserve both their bytes and the previously visible in-memory list.
Ordering is last-played descending, then ID ascending.

`persistence/world_browser.*` owns a separate one-thread `ws::jobs::JobSystem`.
Create, legacy import, rename, delete and mark-played reload and modify the
catalog there and return an owned world-list snapshot; only the owner adopts it
through `poll()`. Native confirmation blocks that worker, never the render loop.
Unavailable confirmation, including the Android implementation, refuses deletion
without changing the world. Selection and new operations are rejected while a
request is active. Play marks the selected stable ID first and constructs the
save service only after success, so browser and saver never write the manifest
concurrently.

Legacy import indexes `seed-<seed>` beneath the same save root without moving or
rewriting its data. `world_paths.hpp` retains the old `saves/seed-<seed>` helper
locations for imports, compatibility callers and deterministic benchmarks;
metadata-only browser code does not depend on gameplay/world/physics headers.

Deletion never enumerates directories, recursively removes a directory, or
derives targets from a display name or seed. It calls `FileSystem::remove` only
for paths recorded in the selected entry. Missing files are harmless; a failed
remove leaves the entry available for inspection/retry. Unrecorded legacy files,
siblings and unrelated save-root files are preserved. If a later manifest write
fails after partial deletion, the durable old entry remains as a stale inventory
rather than silently losing the index.

The save worker reloads, merges and atomically writes the catalog before recovery
or region/session data writes. It records prospective session, recovery, region
and fixed-temp destinations; successful quarantine adds its `.corrupt` path.
No-new-path updates avoid writes. Missing/corrupt catalogs and unknown IDs are
hard save errors, never an invitation to invent a replacement index. This
conservative protocol narrows the unrecorded-file window without widening the
five-verb FileSystem API. It does not make multi-file deletion or recovery
renames transactional.

Fake filesystems and scripted/unavailable message boxes cover catalog failures,
cancellation, managed paths, write ordering, v1 session migration and quarantine
inventory. Engine-free menu tests cover stable-ID selection, pagination and
disabled/busy actions. Native visual/interactive world management and the
one-hour save-session frame-spike capture remain open.

## Localization and localized presentation (T8.5)

`tools/generate_voxel_strings.py` compiles Android-style UTF-8 XML resources into
the app-private generated `voxel_strings.hpp`. `res/values/strings.xml` is the
complete English source and fallback; `res/values-pt-rBR/strings.xml` supplies
PT-BR. A missing translation is emitted as its English source, unknown keys in a
translation are rejected, and printf placeholder counts/types must match.
Translations that reorder values use positional placeholders such as `%1$u` and
`%2$s`; ambiguous mixes, duplicate/gapped positions, `*` width and unsupported
formats fail generation. The CMake resource dependency regenerates the header
without adding a runtime XML/parser dependency to the game.

`localization.hpp` is the only general text-formatting facade. Occasional owned
status/dialog strings use `text::format`; paint paths use fixed `std::array` or
C-array buffers through `text::format_to`. Both bounded forms NUL-terminate and
remove an incomplete final UTF-8 codepoint after truncation. Complete translated
sentences receive values or a language-neutral ingredient list rather than
concatenating translated clauses whose word order could differ. Gameplay retains
numeric `Item` identity; `item_localization.hpp` resolves only its display name.
Language is a persisted session setting and takes effect immediately from the
settings panel. `WS_VOXEL_LOCALE` accepts explicit development aliases, while
persisted values use the closed `Language` enum.

`WorldBrowser::submit` captures the selected locale and passes it into worker
status/dialog formatting. Neither success nor failure presentation consults the
worker's mutable global locale, so an owner-thread language switch cannot
rewrite an in-flight result. Internal filesystem/parser error messages remain
technical detail, but their visible sentence is localized.

`localized_font.cpp` owns the app's font-face composition: the existing 16 px r2d
base face plus the first available platform UI face (Segoe UI/Arial on Windows,
Roboto on Android, DejaVu/Liberation elsewhere). It requests every shipped string
in both locales through `font_request_text` and drains `font_bake_pending`; a
language switch repeats the idempotent preparation. No renderer, Vulkan device
or third-party font header enters the app. `ui_theme.hpp` retains its decorative
5×7 ASCII pixel headings and pixel-art item/tool icons. A heading containing a
codepoint outside that set falls back to the real face stack instead of dropping
accented bytes. Dynamic labels, button captions and footers use codepoint-aware
ellipsizing and fixed panel-width bounds. Numeric counts, keycaps and the
`VOXEL` product mark are
language-neutral, not translation keys.

The focused tests validate all generated UTF-8, fallback/placeholder behavior,
bounded formatting, settings hit-test/layout geometry, session persistence,
worker-locale stability and real OS-face glyph availability for every shipped
codepoint. They also measure fitted footers and exercise repeated glyph
preparation. These are headless metrics and policy checks: native rendered
language switching, font rasterization and visual menu review remain open.

## Accessibility and scalable presentation (T8.6)

`accessibility.hpp` owns the one UI transform used by entry, settings, pause,
inventory/crafting and the playing HUD. Framebuffer dimensions are divided by a
sanitized 0.75–2.0 scale to obtain logical dimensions; the r2d camera is centered
on that logical frame and uses the same scale as zoom. Pointer coordinates are
divided by it before hit-testing. The 3D scene and its target/crack meshes remain
in physical framebuffer coordinates. Nonfinite scales fall back to one. The
settings panel bounds its visible rows, reserves header/footer clearance and
normalizes focus with scroll after resize or navigation. Other fixed-size panels
can exceed a very small logical frame at large scales, so native high-scale
layout acceptance remains open rather than being inferred from camera math.

The ten settings controls share one constrained mutation function. Tab/Down and
Up move focus, Left/Right adjust, and Enter/Space activates non-sliders; explicit
scroll buttons make every row reachable without a wheel. Language/font, palette
and sensitivity side effects are applied only when their values change. Session
JSON stores UI scale, palette, captions, reduced motion and both toggle choices.
The new fields are optional when reading old saves, strictly typed/ranged when
present, and emitted by the same encoder used for migrated and current documents.
Unknown nested settings fields continue to survive.

`ui_theme.hpp` supplies immutable standard and colorblind-safe palette values.
The safe scheme uses blue, yellow and light-coral roles; `apply_palette` changes
app-global paint accents only on the owner thread, while target/crack drawing
receives the selected palette explicitly. Existing target outlines, crack shapes,
labels, numeric durability and the functional mining bar retain redundant cues.
Relative-luminance/contrast helpers are tested against the dark panel roles;
these numeric checks do not establish native readability or universal WCAG
conformance.

`captions.hpp` mirrors break/place `session::SoundEvent`s independently of audio
playback or device availability. Its allocation-free queue holds at most three
four-second rows, coalesces nearby repeated action/direction events, expires old
rows and drops only the oldest when full. Direction is ahead/behind/left/right
relative to the listener's horizontal forward; distance and direction are stored
semantically and formatted as complete localized sentences at paint time.

Reduced motion freezes decorative crack-stage advancement at stage zero and uses
a fixed mining accent, but does not change the mining clock, transactional edit or
progress bar. Toggle mining and sprint use press edges and persistent latches;
modal ownership or disabling the option clears them, and scripted benchmark
movement cannot trigger block edits. These are app-private policies, not a new
ws::input gamepad layer. Rebinding/gamepad navigation remains T8.2, and native
screen-reader integration is not implemented.

Headless tests cover the camera/pointer transform, compact layout, every bounded
keyboard setting, click/scroll resolution, palette application/contrast, caption
direction/coalescing/expiry/capacity, toggle/modal/scripted-input behavior and
strict persistence. Native high-scale rasterization/layout, audible and caption
review, screen-reader behavior and user acceptance remain separate open gates.

### Selective visual-pass integration

The follow-up visual patch remains app-private and preserves the generated
English/PT-BR resources, ten-control settings renderer and every T8.6 behavior.
Placeable items and the non-placeable iron-ore drop draw isometric cubes from
the same `(block, face)` atlas table as the mesher; crafted items retain their
pixel-art fallback. Shared outlined counts, hotbar number labels, a held-item
name tag, crafting have/need amounts and default-value slider ticks improve
readability without adding translated string fragments.

`ui_theme.hpp` owns the decorative steady clock and pulse policy alongside the
palette. Startup, session adoption and live settings changes apply Reduced
motion to it. Reduced motion returns a zero clock/pulse, freezing title cloud
drift, sun/logo/status pulses, button/slot/recipe glows and other decorative
pulses; the held-item tag stays opaque and the active mining crosshair uses a
fixed gold accent. Functional mining progress and the transactional game clock
are unchanged. Geometry, atlas lookup, alpha fading and the animation policy
are headlessly tested; native rendered visual, animation-comfort and high-scale
layout review remain open. This is selective polish, not completion of T8.7's
streamed menu world, real loading progress, transitions or stack drag/drop.

## Corruption quarantine and durable recovery (T3.5)

`SavedChunkSource` accepts an optional recovery handler. A source without one
retains the T3.3 contract: corruption and incompatible versions are hard errors
and never overwrite data. Normal Play configures the handler. Genuine missing
records generate normally; truncated, corrupt, unknown-version and incompatible
generator/content data generate an immutable replacement on the streamer worker
and delegate durable recovery to `ChunkSaveService`. I/O failures never heal.
The generated identity must match the active world before any replacement write.

All quarantine and activation work joins the same one-thread disk pool as
ordinary saves. That serialized worker first rechecks the current target, so a
compatible chunk committed by a racing recovery wins with `replaced=false`. It
encodes the replacement, preserves independently decodable sibling VXCH records
only when the old directory is trustworthy, builds the complete canonical VXRG
container and parses it before touching the active file. A malformed directory
salvages no records through untrusted offsets, but its exact original bytes are
still quarantined.

The recovery staging path is `<region>.recover`; `FileSystem::write` supplies
its `.recover.tmp` temporary write and atomic staging rename. The active region
is renamed to the first free `.corrupt`, `.corrupt.1`, ... path (at most 1,024
probes), then staging is renamed over the active path. Activation failure
attempts to rename quarantine back. Staging, quarantine and rollback failures
are explicit errors. Each rename is atomic through the FileSystem seam, but the
pair is not one transaction; forced-process interruption between the renames
remains an external acceptance gate. Existing quarantine evidence is never
overwritten.

After commit, the disk worker reloads the durable chunk and returns that owned
copy before releasing the disk queue. The streamer adopts exactly this result;
a second streamer-side region read is forbidden because another same-region
recovery could quarantine/reactivate the file between the two reads. Owner
adoption therefore cannot observe a partial recovery: failed commit/reload
returns no `ChunkLoad`. Recovery retains generated origin and does not touch
owner revisions or lifecycle state.

The disk worker records one mutex-protected notice; concurrent incidents only
increase its recovered-chunk count, retaining the first coordinate, quarantine
path and reason. The owner drains it, logs details and shows a nonfatal warning
for eight seconds of Playing time, so loading/modal states cannot expire it
before display. Native HUD visual review and real-filesystem/process-interruption
acceptance remain open.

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
block types. This importer deliberately remains a bounded 256×256×64 source:
imported columns' upper 16×64×16 sections are air. It is not silently widened
to 128-high production streaming. The renderer consumes the same World API.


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
