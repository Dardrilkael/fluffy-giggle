# T0.4 - Replace Minecraft-derived textures (release blocker resolved)

Date: 2026-12-06

## What changed

The game now ships an **all-original block-texture set**; no
Minecraft/Mojang-derived asset, name or workflow remains in the repo.

1. `apps/voxel_game/assets/gen_textures.py` (NEW) - deterministic
   procedural pixel-art generator (25 tiles, 64x64, 16x16 logical
   pixels scaled x4). Fixed per-tile seeds; `--check` verifies the
   committed PNGs are in sync with the script.
2. `apps/voxel_game/assets/textures/*.png` (NEW, 25 files) - the
   generated tiles: grass_top, grass_side, dirt, stone, log_top,
   log_side, sand, water, cobblestone, mossy_cobblestone, planks,
   bricks, glass, leaves, coal_ore, iron_ore, gravel, clay, snow, ice,
   sandstone, mud, red_sand, basalt, peat. Leaves carry cut-out alpha;
   glass is translucent.
3. `apps/voxel_game/assets/atlas_manifest.json` (NEW) - the
   block -> tile-name manifest (ordered fallback lists supported;
   water stays optional). The creator validates the manifest's block
   set against the game's `Block` vocabulary.
4. `apps/voxel_game/assets/LICENSES.md` (NEW) - the license ledger:
   every tile is original work of this repo, MIT (the repository
   LICENSE), with provenance (the generator) recorded.
5. `scripts/create_atlas.py` - REWRITTEN to consume the asset directory
   + manifest instead of Minecraft resource-pack naming: default
   assets `apps/voxel_game/assets/textures`, default manifest
   `atlas_manifest.json`, `--assets/--manifest/--check` flags. The
   Minecraft-specific biome-tint baking (grayscale masks x temperate
   tint) is gone - the game's art ships pre-colored. Animation-strip
   frame-0 crop, NEAREST resampling, first-use slot assignment and the
   deterministic `--check` contract are unchanged.
6. `apps/voxel_game/src/texture_atlas.hpp` - regenerated (25 tiles;
   slots 0-14 keep the historical first-use order, 15-24 add one slot
   per late block). The compile-time guard in world.cpp (atlas rows ==
   `Block` count) passes unchanged.
7. Tests: the atlas pins in `test_voxel_logic.cpp` renamed to the new
   tile names and extended to pin the full 25-slot manifest; the
   "cut-out" test now counts ice's OWN tile (the mesher's cut-out rule
   is per-block `RenderClass`, and the shipped set no longer makes ice
   share glass's tile - slot 18 is ice).
8. Identity audit: "Minecraft-style" (README), the Minecraft
   player-size comment (`test_voxel_proto.cpp`), and the "resource
   pack" comments (README, `main.cpp`) are reworded; block names and
   tile names are generic material terms. The remaining
   "Minecraft" mentions in the tree are the production plan's own task
   text and the archived docs (`docs/claude-md-archive.md`), which
   describe history rather than ship assets.

## Verification

- `python3 apps/voxel_game/assets/gen_textures.py --check` - in sync.
- `python3 scripts/create_atlas.py --check` - in sync (25 tiles).
- Tile sanity (size/variance/alpha/palette-distinctness check on all
  25 tiles) - all OK (glass/snow are intentionally near-flat).
- Suites: test_voxel_logic 53/53 (576,525 assertions),
  test_voxel_terrain_import, test_voxel_block_defs, test_voxel_mining,
  test_rgba_terrain_core, test_physics, test_gameplay_inventory - all
  green.
- `voxel_game` smoke-run under the headless bench (Xvfb + llvmpipe):
  boots, uploads all tiles through the bindless texture table,
  completes the bench run.

## Files touched

NEW: apps/voxel_game/assets/{gen_textures.py, atlas_manifest.json,
LICENSES.md, textures/*.png (25)}
REWRITTEN: scripts/create_atlas.py
REGENERATED: apps/voxel_game/src/texture_atlas.hpp
EDITED: apps/voxel_game/README.md, apps/voxel_game/src/main.cpp
(comments), libs/physics/tests/test_voxel_proto.cpp (comment),
apps/voxel_game/tests/test_voxel_logic.cpp (atlas pins + ice tile),
docs/VOXEL_GAME_PRODUCTION_PLAN.md (checkbox).

## Follow-ups

- The preview `download/atlas_preview.png` is a generated artifact
  (gitignored, like `download/` at large).
- T4.9 moves per-block biome tinting into vertex color later; the
  current art is pre-tinted temperate (documented in the README).
