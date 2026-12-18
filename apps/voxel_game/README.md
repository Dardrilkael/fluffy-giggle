# ws voxel — a first-person voxel sandbox

A first-person voxel sandbox built entirely on the `fluffy-giggle` (ws)
C++20 framework — **no third-party header ever appears in this app's code**
(the workspace rule): Vulkan sits behind `ws::ui`'s r2d/r3d renderers,
Jolt behind `ws::physics3d`, OpenAL Soft behind `ws::audio`.

## What you get

- **A streamed, deterministic production world**: horizontal 16×16 columns,
  each holding two independently meshed 16×64×16 sections over a 128-block
  world height, are generated directly from
  `rgba_terrain_core::WorldSampler`'s typed elevation, climate, biome and
  globally routed hydrology regions. Each job samples the chunk plus a
  table-derived seven-cell halo, then runs ordered terrain, surface, cave, ore,
  decoration/structure and fluid passes over one cached column field. Normal
  Play performs no PNG encoding, decoding or file I/O. Loading, saving and
  eviction remain column-granular; meshing and rendering use vertical section
  addresses. The current production
  plan is a finite 4096×4096-block world centered on signed game coordinates
  `[-2048,2047]` (default seed `0xC0FFEE`).
- **World management**: the title screen lists stable-ID worlds by last-played
  time, five per page. Type a name and choose a seed to create a world; select a
  row to load, rename or delete it. Renaming changes metadata, not the save
  directory. Delete asks for native confirmation and removes only files recorded
  for that world. **Import Current Seed** indexes an existing pre-T3.7
  `saves/seed-<seed>` save without moving it. Play pre-warms shared plan
  hydrology on a worker, selects a deterministic safe spawn when no valid saved
  pose exists, and waits for the required collision neighborhood before entering
  gameplay. **Generate Optional PNG Preview** separately exports a centered
  256×256 region for inspection; it is never required to create or play a world.
- **A first-person player**: WASD movement, mouse look, space jump
  (~1.5 m apex — clears a full block with margin), shift sprint. The
  player uses a backend-independent swept-AABB character controller
  against the chunk data directly: no static terrain rigid bodies and no
  player rigid body. Collision work is limited to the player's swept
  local bounds, with axis-separated wall sliding, overlap recovery,
  jump buffering and coyote time. Jolt remains available through
  `ws::physics3d::World3D` for ordinary dynamic objects.
- **Block interaction**: hold left mouse to mine (progress bar under the crosshair, crack overlay on the target block); right mouse places the selected hotbar stack and consumes one item. The DDA raycast has a 7-block reach and placement cannot entomb the player. Mining speed depends on the held tool: pickaxes are fast on stone/ore, axes on wood, shovels on dirt/sand. Stone and ore require a pickaxe to drop anything; iron ore needs stone tier or better. Tools wear out (durability bar on the hotbar); the bare hand never breaks but is slow on hard blocks.
- **Expanded blocks**: cobblestone, planks, bricks, glass, leaves, coal/iron ore, gravel, clay, snow, ice, sandstone, mud, mossy stone, red sand, basalt and peat. Each block has its own generated tile (see "Texture assets"). Leaves use a cut-out alpha pass; glass and ice are rendered in that same no-depth-write pass. Face culling preserves opaque neighbor faces behind cut-out materials.
- **Inventory and crafting**: 27 stackable slots, a 9-slot hotbar, stack limit 64, item counts, and a 15-recipe book (6 material recipes + 9 tool recipes). Tools occupy individual slots and carry durability. E opens inventory, C opens crafting (two-column panel), F1/F2/F4–F12 craft the first 11 listed recipes when materials are available; F3 is reserved for diagnostics and later recipes are click-only. All recipes are also clickable.
- **Tools**: three tiers (wood/stone/iron) of pickaxes, axes and shovels. Each tier is faster and more durable than the last (speed 2/4/6, mining level 1/2/3, wear 60/132/251). Crafted from planks/cobblestone/iron ingots + sticks (shapeless).
- **HUD**: crosshair with mining progress bar, a 9-slot item hotbar (keys 1–9) with durability bars on tools, isometric block icons using the mesher's atlas tiles, outlined stack counts and slot-number labels, a held-item name tag, an FPS counter, position/grounded readout, and the controls line.
- **Audio**: synthesized place/break "tock" one-shots (in-memory PCM
  through `ws::audio::SoundDesc` — no asset files).

## Terrain-generation ownership

`libs/rgba_terrain_core/src/world_sampler.cpp` is the single authoritative
2D world generator used by both direct production streaming and the optional
PNG preview/import pipeline. It owns gradient
noise, continental and regional terrain, climate, biome selection, and
finite-world hydrology. The game-specific world profile is centralized in
`src/terrain_world_profile.hpp`; its feature scales are expressed in world
units (one block = one unit), not recomputed from image dimensions.

`generate_synthetic_map()` remains available for source compatibility with
older callers and tests. It is only a v1 RGBA adapter over `WorldSampler`;
it no longer owns a second noise, climate, biome, or river algorithm. Its
legacy channel packing is retained, so old consumers can continue reading
the original material and biome/flag fields. New production code should
construct a `WorldSampler` and use `generate_rgba_region()` with the v2
`MaterialFeatureFlags` / `BiomeId` layout.

The production sampler runs deterministic stream-power hydraulic incision
and thermal talus relaxation over the complete finite routing grid before
final D8 flow accumulation. The resulting elevation offsets are interpolated
into the RGBA map, so independently generated chunks share the same eroded
surface. This whole-world pass is used when the routing grid fits the
existing one-million-cell safety limit; oversized worlds retain the bounded
local hydrology fallback without global erosion. Set
`WorldHydrologySettings::erosion_enabled = false` only for baseline
comparisons or intentionally un-eroded test maps.

The voxel-only detail passes are deliberately separate from 2D world
generation: caves, ores, trees, ruins and villages are gameplay details, not
competing sources for the production terrain surface, climate, or river
network. `production_content.hpp` holds their compiled rules. Region-seeded
features are ordered globally and clipped to each result chunk, including at
shared corners, so completion order cannot change the world. The older
`World::generate()` implementation remains only as a standalone compatibility
path for headless logic tests and the opt-in benchmark; it is not the normal
gameplay world-generation path.

## Generating and loading worlds

**Play World** uses the selected manifest entry's stable path and identity.
Managed saves live under `saves/worlds/<16-digit-id>/`; imported old saves stay
under `saves/seed-<seed>/`. The shared atomic `saves/worlds.json` catalog records
names, IDs, paths, timestamps, seed/generator/content identity and known files.
It initializes the shared
4096×4096 plan hydrology once on a worker. Each generation job then samples
its own 16×16 typed region plus a seven-cell halo (30×30, clipped at plan
edges), caches the sampled columns and applies six ordered passes: sampled
terrain/climate, biome surface, caves, ores, decorations/structures and fluid
fill. The halo keeps biome slopes, feature supports and cross-chunk geometry
independent of artificial sampler-region edges. Chunks can stream across
signed coordinates and beyond the old 256×256 preview footprint. Out-of-plan
addresses are rejected before submission. Generated chunks carry generator
version 2 and content version 1; persistence requires that exact identity and
has no implicit migration (T3.3). The T2.7 acceptance suite reproduces one
signed 5×5 area across 20 seeded request orders at each of 1, 2, 4 and default worker counts, including
cold/pre-warmed and copied samplers, cancellation/retry and eviction/reload.

**Generate Optional PNG Preview** independently exports the centered 256×256
region at sampler origin `(1920,1920)`, corresponding to signed game origin
`(-128,-128)`, and writes these files relative to the process working
directory:

```
worlds/generated-world/terrain.png
worlds/generated-world/terrain.rgba-terrain
```

The PNG uses RGBA terrain v2: R/G are 16-bit height, B stores the surface
material and feature flags, and A stores the full biome ID. Its sidecar and
`maps.json` also record the seed, 4096×4096 plan, preview origin, generator
identity, generator version 2 and content version 1.
Only an explicit preview/import action reconstructs a bounded voxel volume
from these files.


The same generation pass also writes the typed, reusable data-map collection
under `worlds/generated-world/maps/`. These maps are data products, not
display-only diagnostics:

- 16-bit grayscale PNGs: `elevation.png`, `temperature.png`,
  `humidity.png`, `precipitation.png`, `orographic-lift.png`,
  `rain-shadow.png`, `ocean-moisture.png`, `flow-accumulation.png`,
  `river-strength.png`, `lake-depth.png`, `river-influence.png`,
  `mountain-peak-distance.png`, `hydraulic-erosion-delta.png`,
  `thermal-erosion-delta.png`, `fluvial-terrain-delta.png`.
- 8-bit grayscale categorical PNGs: `ocean-mask.png`, `biome-id.png`,
  `ecosystem-id.png`, `material-id.png`, `feature-flags.png`,
  `drainage-direction.png`, `stream-order.png`, `river-class.png`,
  `lake-mask.png`. Values are exact IDs/flags, not colorized previews.
- `watershed-ids.u32le`: one unsigned 32-bit little-endian watershed ID per
  pixel, row-major. This preserves basin identifiers beyond the 8-bit range.
- `maps.json`: dimensions, coordinate origin/convention, 1 metre per pixel,
  layer meaning, bit depth, units, encoding, and physical decode ranges.

The original RGBA v2 `terrain.png` and `.rgba-terrain` sidecar remain the
voxel import source. The additional maps do not change or participate in the
game's terrain reconstruction. The exported preview is 256×256 at 1 metre per
pixel, while the production sampler plan is 4096×4096. Multi-resolution
regional tiling and hydrology beyond that finite plan are future work.

Each generated world also writes diagnostic preview PNGs under
`worlds/generated-world/diagnostics/`. These are display-only outputs and do
not participate in world loading:

- `temperature.png`, `humidity.png`, `precipitation.png`
- `orographic-lift.png`, `rain-shadow.png`, `ocean-moisture.png`
- `flow-accumulation.png`, `river-strength.png`
- `drainage-direction.png` (eight distinct colors for D8 directions; black
  represents a sink)
- `stream-order.png` (Strahler order), `river-class.png` (stream, river,
  major river), and `watershed-basins.png` (stable outlet-basin labels)
- `river-influence.png` (channel/bank/floodplain influence) and
  `mountain-peak-distance.png` (distance-derived mountain-system influence)
- `lake-depth.png`, `lake-basins.png`
- `erosion-delta.png` (red = hydraulic incision, blue = hydraulic deposition)
- `hydraulic-erosion-delta.png`, `thermal-erosion-delta.png`, and
  `fluvial-terrain-delta.png` (the three terrain-shaping contributions
  visualized separately)

The accumulation, lake-depth, river-influence, and geomorphology-delta
previews use normalization across the entire routing grid, so their values
remain visually consistent when the same world is generated in separate
regions. The watershed, Strahler and river-class layers are categorical
diagnostics; their labels are stable for a given seed and world extent. A separate
`.rgba-voxels` file is not required. Preview generation and Play pre-warm stay
on workers. Normal chunk generation also runs on workers; world adoption and
GPU mesh upload happen on the main/render thread.

On Android, the app's working directory is changed to its private internal
data directory, so the generated files stay inside app storage. The desktop
path is relative to the directory from which `voxel_game` is launched.

## Controls

| Input | Action |
| --- | --- |
| mouse | look (free-cursor deltas — no pointer lock exists in the shell yet) |
| W A S D | move |
| space | jump |
| shift | sprint |
| 1–9 | hotbar select |
| E | inventory |
| C | crafting |
| F1/F2/F4–F12 | craft the first 11 listed recipes |
| F3 | toggle diagnostics (never crafts) |
| LMB | break block |
| RMB | place block |
| esc | pause menu |

Settings also supports **Tab/Down** and **Up** to move focus, **Left/Right**
to adjust the focused option, and **Enter/Space** to activate a non-slider
option. Its ten rows include UI scale (75–200%), a colorblind-safe palette,
sound captions, reduced motion, and toggle alternatives for held mining and
sprint. Captions describe break/place direction and distance without requiring
an audio device. Reduced motion freezes decorative crack-stage animation but
keeps the real mining clock and progress bar. Toggle latches clear whenever a
modal takes input.

## Texture assets

The atlas is generated from the game's own original texture set; do not
edit `src/texture_atlas.hpp` by hand. All block tiles are **original
procedural pixel art** produced by
`apps/voxel_game/assets/gen_textures.py` (license ledger:
`apps/voxel_game/assets/LICENSES.md`); no third-party or other-game
assets are used anywhere.

The tile set and the block→face mapping live in
`apps/voxel_game/assets/atlas_manifest.json` (a block's face group may
name an ordered fallback list; the first existing tile wins). To
regenerate everything from source:

```
python3 apps/voxel_game/assets/gen_textures.py     # the tiles
python3 scripts/create_atlas.py                    # the atlas header
python3 scripts/create_atlas.py --check            # verify in sync
```

With the shipped asset set, the generator resolves 25 distinct tiles
(one per block after the base eight: grass top/side, dirt, stone, log
top/side, sand, water, cobblestone, planks, bricks, glass, leaves,
coal/iron ore, gravel, clay, snow, ice, sandstone, mud, mossy
cobblestone, red sand, basalt, peat). It writes the PNG data and the
block-to-face table into `src/texture_atlas.hpp`, plus
`download/atlas_preview.png`. The generator prints the resolved slot
manifest, so missing or incorrectly selected tiles are immediately
visible. The game has a compile-time guard that rejects an atlas whose
block rows no longer match the `Block` enum.

A custom asset directory or manifest can be passed with `--assets
<dir>` / `--manifest <file>`; the manifest's block set must match the
game's `Block` vocabulary exactly.

## Building

The repo's presets, unchanged (CMake ≥ 3.28, Ninja):

```
cmake --preset linux          # or: debug / release / linux-asan
ninja -C build/linux voxel_game
./build/linux/bin/voxel_game
```

Windows: `cmake --preset vs-debug` / `vs-release`, then build the
`voxel_game` target. Android: the NDK preset — the app has an
`android_main` entry (the bounce app's glue pattern); the game is
desktop-first, so on a phone the HUD renders and tap-to-break works
(primary touch bridges to mouse button 0), but look needs the platform's
next pass (drag-look).

Note: the app appears in the configure automatically only when its whole
lib set is configured (`ws_want_voxel_game`); a subset build that omits
`ui`, `physics`, `audio`, `gameplay`, `world` or `rgba_terrain_core` silently
skips the app (the repo's gating contract).

## The architecture

```
src/chunk_layout.hpp  the selected 16×64×16 section dimensions, 128-block world
                      height, section-major indexing and signed vertical addresses.
src/chunk_mesher.hpp  the generalized production greedy mesher; vertical halo cells
                      suppress faces between neighboring sections.
src/world.hpp/.cpp    the sparse voxel data model and 3D detail pass (caves, ore,
                      vegetation), independent chunk generation and a zero-copy
                      VoxelGrid3D view over columns.
src/chunk_streamer.hpp/.cpp / chunk_source.hpp
                      bounded saved/generated requests/Results and eviction on
                      the shared ws::jobs pool; only the owner thread mutates
                      World, and adoption statistics distinguish both origins.
src/persistence/chunk_codec.* / region_store.* / saved_chunk_source.*
                      app-owned VXCH chunks, atomic sparse VXRG regions and
                      saved-first acquisition over the settings FileSystem.
src/persistence/chunk_saver.*
                      bounded immutable snapshots and exact-revision completion
                      on the owner; one dedicated worker performs five-second
                      autosave, pause drain, orderly-exit flush and recovery
                      marker ordering without disk I/O in the frame loop.
src/persistence/world_manifest.* / world_browser.*
                      stable-ID atomic catalog, validated names/paths and
                      recorded-file deletion on a serialized catalog worker.
src/production_terrain.hpp/.cpp
                      pure sampled-halo generation, six ordered passes and
                      deterministic feature-site inspection.
src/production_spawn.hpp/.cpp
                      sampler-only safe-spawn search and the plan-clipped 3×3
                      entry neighborhood; no resident World is needed to probe.
src/walk_bench.hpp    unclamped production-walk timing, owner-thread queue
                      observations and exact retained-frame percentiles.
benchmarks/capture_walk.ps1
                      two-minute default Release capture with external process
                      memory samples; the full ten-minute gate remains separate.
benchmarks/capture_scale.ps1 / summarize_scale.py
                      repeatable fixed-camera distance captures, 250 ms process
                      memory samples and text/JSON summaries with a steady-scene
                      check; no image inspection or renderer behavior changes.
src/production_content.hpp
                      compiled ore/decoration tables and feature-halo derivation.
src/terrain_world_profile.hpp
                      shared world-unit scales and output settings for the
                      authoritative WorldSampler pipeline.
src/inventory.hpp     stackable item inventory, recipe definitions and atomic crafting.\nsrc/player.hpp/.cpp   the FPS character controller: yaw/pitch look,
                      gravity/jump integration, swept-AABB movement,
                      axis-separated sliding and probe-based grounding.
libs/physics/...      backend-independent VoxelGrid3D: bounded occupancy
                      queries, Amanatides-Woo DDA raycast, AABB overlap,
                      swept-AABB collision and penetration recovery.
src/renderer.hpp/.cpp the game→render coordinate bridge: camera and light;
                      draws every chunk mesh.
res/values*/strings.xml / src/localization.hpp
                      generated English/PT-BR resources, English fallback,
                      positional formatting and locale selection.
src/localized_font.* / src/item_localization.hpp
                      lazy OS-font face/glyph preparation and item presentation.
src/ui_theme.hpp      Slate & Moss drawing theme, pixel-art headings/icons,
                      real-font fallback, UTF-8-safe fitting and accessible palettes.
src/accessibility.hpp shared logical-UI camera/pointer transform and reduced-motion policy.
src/captions.hpp     bounded positional sound-caption queue, independent of audio output.
src/settings_menu.hpp constrained settings values, scrolling and keyboard focus semantics.
src/main.cpp          the VoxelApp: title/pause menus, input mapping,
                      world generation/loading, block interaction, HUD and audio.
src/terrain_world_io.* the app-owned RGBA v2 PNG writer and PNG-to-world importer.
```

Two coordinate frames, spelled once each (see `world.hpp`'s header
comment): **game space** (right-handed, +Y up, one block = one meter —
physics, player, raycast, the block table) and **render space** (r3d's
+Y-down world — the mesher emits render-space geometry directly, the
camera builder mirrors the player's pose).

## Production walking regression capture

After building Release, run the following from any directory with Windows
PowerShell 5.1 or later:

```powershell
apps/voxel_game/benchmarks/capture_walk.ps1
```

The default is a 120-second Playing-interval capture at requested 1920×1080
with vsync off. It writes timestamped `walk.log`, `walk.stderr.log` and
`memory.csv` files under `benchmark-results/walk/`; no benchmark artifacts are
source-controlled. `-Seconds 600` selects the production plan's longer
acceptance duration, but duration alone does not prove continuous movement:
inspect the position series and generation/upload activity as well as the
summary percentiles.

## Known limits (the honest list)

This is the live source of truth for what the game does NOT do yet; each
production-plan task that changes ownership or behavior edits this list
(the work itself is tracked in `docs/VOXEL_GAME_PRODUCTION_PLAN.md`).

**World and simulation**
- Chunk lifecycle and bounded streaming run for both production and the
  legacy/benchmark world on the shared `ws::jobs` pool. Normal Play samples
  typed regions directly, with shared hydrology and no PNG work. Production
  is finite at 4096×4096 blocks; larger globally routed/eroded worlds require
  cached regional flow graphs. Spawn selection and finite-boundary collision
  have headless coverage, but the ten-minute continuous-walking and
  target-GPU frame-time acceptance runs remain open. The completed 120-second
  local regression stopped against a terrain wall after 43.195 blocks, then
  remained stationary; its stationary frame-time/memory plateau is not moving
  streaming acceptance, and its 18 frames over 50 ms do not meet a no-hitch
  claim.
- T3.1–T3.7 provide app-owned VXCH v1 chunk encoding, VXRG v1 sparse
  32x32-chunk regions, saved-first streaming, bounded asynchronous saves,
  opt-in corruption recovery and complete versioned player/world sessions, with
  stable chunk/region wire contracts in `libs/world/FORMAT.md`. Normal Play
  reads compatible records from the selected stable-ID world (or its non-moving
  legacy `saves/seed-<seed>` import) inside existing bounded streamer jobs; only
  a genuine miss generates unconditionally. Production hands damaged or
  incompatible data to the dedicated disk worker, which preserves valid sibling
  records, quarantines the original to a fresh `.corrupt[.n]` path, activates a
  validated regenerated region and returns the reloaded durable chunk. Sources
  without that handler still reject damage, and I/O failures never regenerate
  or overwrite data. Region updates validate old records, preserve untouched
  VXCH bytes and atomically replace complete files. Every real edit advances an
  app-owned revision, and successful writes clear only their exact snapshot;
  generated and loaded terrain starts save-clean. `ChunkSaveService` snapshots
  at most eight chunks per batch on the owner and integrates at most two
  outcomes per normal update. One dedicated disk worker performs all region,
  session, directory and recovery I/O: autosave runs every five seconds, pause
  requests a nonblocking drain, and orderly exit flushes remaining edits.
  Recovery content is written before its marker, regions and the session commit
  before cleanup; failures preserve old saves and keep unsaved revisions dirty.
  Corruption incidents coalesce into one bounded nonfatal HUD/log notice.
  Session v2 stores exact position/velocity/yaw/pitch, all inventory slots/tool
  wear, hotbar, game time, settings, world name/creation timestamp and identity;
  v1 migrates explicitly and unknown fields survive. Startup loads before
  streaming/saving, then restores a saved pose only when its collision
  neighborhood is resident and clear, otherwise retaining other progress and
  using safe spawn. Newer/malformed/incompatible sessions are not overwritten.
  Deterministic tests cover edit/quit/relaunch and every session field.
  T3.7 adds stable-ID create/list/load/rename/delete and non-moving legacy
  import. Catalog writes and native confirmation run on their own worker; delete
  is limited to recorded files, so unrecorded legacy and unrelated files survive
  by design. Health/survival state remains a later task. Native world-management,
  production-process relaunch, forced-process interruption, visual recovery and
  one-hour save acceptance have not been run. Android currently refuses delete
  because native confirmation is unavailable there.
- No lighting beyond one fixed directional light + ambient:
  `BlockDef::emitted_light` is declared but unused; there is no
  day/night cycle, fog or clouds (plan Phase 5).
- Water renders exposed top surfaces for lakes and river channels, but
  has no side-wall rendering, animated flow, swimming or buoyancy
  physics.
- No entities, mobs or dropped items; no health/hunger, combat,
  containers or furnaces (plan Phase 6). Several placeholder blocks drop
  dirt instead of real items.
- The voxel collision view reads the world's current chunk data on every
  query. Edits become collision-visible immediately; there is no
  collision-mesh rebuild or per-voxel rigid-body lifecycle. Movement treats
  unloaded, below-world and out-of-plan cells as solid so the player cannot
  enter pending terrain or fall out of the finite plan. Interaction rays use a
  separate visible-data policy: unloaded cells read as air and are not
  targetable.

**Rendering**
- Terrain uses the packed `ws::ui::r3d` voxel path: 12-byte `VoxelVertex`
  (chunk-local `u16` positions, byte UV repeats, exact atlas tile, face, AO and
  reserved light), 32-bit indices and at most one mesh handle per nonempty
  opaque/cutout/liquid class per vertical section. The mesher returns all three
  class entries, including empty ones, but empty classes own no GPU handle.
  Different tiles never merge into one greedy quad. One combined 16-column
  atlas holds 64-pixel tiles in 72×72 cells with four-pixel replicated gutters;
  its flat per-vertex tile selection, continuous-UV LOD and gutter-derived LOD
  cap work in both bindless and chunked texture tiers. Individual tile textures
  remain for HUD icons and generic reference draws. Opaque writes depth and is
  the only terrain shadow caster; cutout then liquid depth-test without depth
  writes and use stable far-to-near ordering with total tie-breakers.
  Crack/target overlays still use generic 32-byte `Vertex3D`. Both families
  share one directional light and one fitted orthographic shadow map (opt-in
  for benchmark experiments only, disabled in the normal scene). There is no
  instancing, indirect draw or distant LOD yet (plan Phase 4). Generic and
  packed meshes share large device-local arena blocks with reusable fenced
  staging, explicit vertex/index offsets and frames-in-flight retirement;
  compaction relocates into fresh blocks rather than overwriting recorded
  ranges. T2.5 chose two 16×64×16 sections per 128-high column; its CPU
  staging/visibility metrics are not GPU frame percentiles. Packed shadow
  compilation is lazy, and shadow-enabled correctness on the old-AMD reference
  driver remains unproven. Windows GPU readback checks packed/generic cubes,
  mixed-tile and real-world atlas sampling plus application-frame horizon/turn
  behavior and the three-draw section budget in both descriptor tiers, but uses
  the legacy world at 320×240; it is not production-streamer or target-GPU
  acceptance. Mixed-tile comparisons are byte-exact; real-world normalized
  atlas-address differences are bounded to one output-channel LSB.
- T4.3's matching settled-512 Release captures reduce draws from 7,988 to 2,740
  (-65.70%, 2.07 per visible section), update/wall p95 from 14.007/19.138 to
  12.322/14.476 ms, and peak private process memory from 719.391 to 711.180 MiB;
  GPU p95 is effectively unchanged at 6.954 -> 6.972 ms. Tail draw submission
  falls 37.52%. The packed path's same-topology upload saving remains 52.63%
  from T4.2, not a new T4.3 byte reduction. This is not a uniform performance
  win: settled 128 update/wall/GPU p95 regresses 10.04%/16.18%/52.89%, and
  settled 256 regresses 122.11%/73.20%/37.23%. The standard 512 GPU p95 also
  rises 14.17%, but that capture remains a different streaming transient with
  more completed work. Added atlas fragment work is consistent with the
  small-scene GPU costs, but whole-command-buffer timestamps cannot prove
  per-stage causation; the 256 update-tail cause remains unresolved. See
  `benchmark-results/voxel-t43/` for every run, p50/p95/p99, range, upload and
  memory value and the rejected incomplete extended launch. The fixed
  distance-64 regression still uses the legacy 64-high generator, so its
  startup/geometry figures are not interchangeable with the production-layout
  benchmark. No declared-target-GPU p95/p99 or hitch acceptance exists yet.
- T4.4 replaces per-mesh host-visible allocations with shared device-local
  arena storage and replaces the two-result upload rule with 1 MiB/update,
  4 MiB bounded carry and eight results/update; an oversized first result still
  makes progress. Terminal results remain cached until admitted, stale results
  cost zero upload bytes, and a failed multi-class replacement preserves the
  previous complete section. Headless and real-GPU tests cover budget carry,
  growth, staged offsets, compaction, retirement, failure/retry and zero idle
  uploads. Matching settled-512 Release captures retain 2,740 draws and GPU p95
  changes only +0.26%, but update/wall p95 regresses from 12.322/14.476 to
  17.522/19.496 ms (+42.20%/+34.68%). Settled 128 update/wall p95 also regresses
  48.28%/21.75%; 256 improves both with wide run-to-run tails, and standard 512
  remains a streaming transient. These are unresolved reference-host costs,
  not a uniform optimization win. Per-mesh submission and automatic-compaction
  attribution, dedicated VRAM, moving/edit workloads and declared-target
  acceptance remain open. See `benchmark-results/voxel-t44/` for every
  percentile, range, upload and process-memory value.
- T4.5 bakes four-corner AO from each visible face's exterior side/diagonal
  probes and preserves it through the packed vertices. AO and reserved-light
  signatures join the greedy keys: nonuniform faces stay 1×1, equal uniform
  signatures merge, and flat AO3 planes retain their old geometry. Edits dirty
  the deduplicated resident sections in a 27-cell neighborhood so diagonal and
  vertical AO seams update. Packed terrain shades AO as
  `0.45 + 0.55 * AO/3`; AO0 retains 45%, AO3 is unchanged, generic meshes retain
  their old behavior and propagated light remains unshaded until Phase 5.
  Headless tests cover occlusion, halos, exact merging and invalidation;
  both-tier Vulkan readback checks numeric attenuation, light inertness and
  AO-aware atlas/standalone equivalence. AO rides the existing normal varying's
  `w` component; four extended attempts with a separate location-4 varying lost
  the old-AMD reference device, while the final shared-varying executable
  completed all twelve accepted captures. Settled 512 retains 2,740 draws but
  rises from 682,486 to 1,404,392 triangles and from 6.990 to 9.528 ms GPU p95
  (+36.31%). Startup common-region packed bytes rise 112.07%, meshing time rises
  24.16%, and settled peak private process memory reaches 1,289.0 MiB (+73.52%).
  The standard 512 capture remains a streaming transient. Every p95 regression,
  rejected capture and the controlled shader-interface investigation is recorded
  in `benchmark-results/voxel-t45/`; this is not a uniform performance win.
  Khronos validation, native visual review, declared-target performance and
  other external acceptance remain open.
- T4.6 retains per-section frustum culling and adds worker-derived connected
  face visibility for enclosed scenes. The frame flood preserves independent
  entry-face paths, uses retained/bounded scratch, and conservatively restores
  all frustum-visible geometry for pending neighbors or blocked cameras.
  Exposed surface scenes skip flooding. Geometry and snapshot-derived metadata
  commit together; stable mesh links avoid frame-loop map lookups. Sealed-room
  off/on output and pending fallback are pixel-exact in both Vulkan descriptor
  tiers. Automatic mode is a measured policy, not a uniform win: standard
  sealed 128/256 update/wall/GPU p95 improve 30.67/54.90/49.62% and
  66.67/62.77/60.99%, while transient sealed 512 update p95 regresses 9.21%.
  Settled sealed wall/GPU p95 improve 9.38/58.16%, but update p95 improves only
  4.17% with wide run variation. Terrain update/wall p95 regress 15.86/14.92%
  settled, with larger small-scene and p99 regressions. Settled sealed-auto
  tail draw submission is 0.874 ms against 10.856 ms update, so indirect draws
  were not added. Every delta, startup cost and rejected extended device-loss
  capture is in `benchmark-results/voxel-t46/`. Declared-target, native,
  moving/edit, per-pass and long-soak acceptance remain open.

**Input, UI, platforms**
- Mouse look is free-cursor (window-edge clamped): the shell has no
  pointer-lock seam yet; the deltas are the same, the pointer stays
  visible.
- Controls are hard-coded keys, not rebindable; there is no gamepad
  support (plan Phase 8).
- Android: tap-to-break works (touch bridges to mouse button 0) but there
  is no drag-look, virtual joystick or on-screen buttons yet, and the
  HUD is desktop-sized.
- English and PT-BR player text lives in UTF-8 resources under
  `res/values/strings.xml` and `res/values-pt-rBR/strings.xml`; Settings can
  switch language immediately and the choice is saved in the world session.
  The font stack lazily prepares both locales and accented headings use real
  font glyphs when the decorative ASCII pixel font cannot represent them.
  `WS_VOXEL_LOCALE=pt-BR` is a development override. Underlying filesystem and
  parser diagnostics remain technical English detail inside localized error
  sentences. Native visual review of both languages and runtime switching is
  still open; headless tests prove resources, glyph coverage, persistence and
  layout bounds, not rendered pixels.
- T8.6 adds 75–200% UI scaling with matching pointer transforms, a safe
  blue/yellow/light-coral palette, localized positional break/place captions,
  reduced decorative motion, toggle mining/sprint, and keyboard operation of
  all ten settings rows. These values persist in session JSON; older saves use
  their defaults and malformed new fields are rejected. Captions cover the
  current break/place sound vocabulary, not future ambience, music or mobs.
  Reduced motion covers crack stages and the integrated decorative menu/HUD
  animation, not later weather or particle systems. Gamepad navigation and
  rebinding remain T8.2, and native
  screen-reader integration is not implemented. Fixed-size entry/inventory/
  crafting panels can exceed very small logical frames at large scales; native
  high-scale layout, readability, audible/caption and user acceptance remain
  open. Headless contrast, geometry and scripted-input tests do not close those
  gates.

**Engineering**
- The shell is decomposed (plan Phase 1): `main.cpp` composes the
  app-owned modules (`gameplay_session`, `input_mapper`, `hud`,
  `menus`, `screens`, `world_loader`, `audio_bridge`) with the
  gameplay loop headless-testable via `test_voxel_session`.
- The GPU frame harness (`WS_VOXEL_GPU_TESTS`) runs only where a Vulkan
  device exists: CI has none, so it is exercised on Windows GPU hardware
  and smoke-tested on software Vulkan (llvmpipe).
- Perf baselines live in `benchmark-results/voxel-baseline/`: the T0.3
  table is a software-rendering (llvmpipe) capture and stays the
  reference for CPU columns, while the Windows dev-host capture beside
  it (MSVC debug build, a 2014-era AMD Radeon R7 200 - older than the
  declared target machine) covers hardware-GPU frame times. The 5 %
  regression rule needs the measured same-build noise band that
  `hardware-windows-noise-distance-64.txt` records: between runs of one
  build on that host the startup columns swing up to 26 % and update p95
  up to ~35 %, so single-run deltas of that size are noise, not
  regressions. No hardware capture on a machine meeting the section 11
  target exists yet (plan Phase 4).
- T4.1 adds the current Release 128/256/512 profile in
  `benchmark-results/voxel-t41/`. Standard 23-second captures settle at 128 and
  256; at 512 they are explicitly still-streaming transients. Three extended
  83-second captures settle at 7,988 visible draws, 682,388 triangles,
  update/wall/GPU p95 of 13.583/18.721/6.587 ms and 870.117 MiB peak private
  process memory on the Radeon/i3 reference host. Whole-frame Vulkan timestamps
  do not provide per-pass attribution. The target remains 1080p/60 FPS on a
  2020-or-newer 6 GB GTX 1660 / RX 5600-class GPU, and no such acceptance run
  exists yet. `benchmarks/capture_scale.ps1` and `summarize_scale.py` reproduce
  the text/JSON evidence without image inspection.
