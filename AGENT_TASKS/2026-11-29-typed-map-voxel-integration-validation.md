# Typed-map terrain integration validation

Run from the repository root on the Windows development environment.

## Build and tests

1. Configure/build the normal project with the existing project preset.
2. Run test_rgba_terrain_core and test_voxel_terrain_import.
3. Run test_voxel_logic (includes the water-face meshing regression).
4. Run the game, generate a fresh world, and confirm the preview is still available before pressing Play.

## Required checks

- Confirm worlds/generated-world/maps/ contains every file named in maps.json, including lake-bed-elevation.png and mountain-strength.png.
- Confirm the two new continuous maps are 16-bit grayscale PNGs and preserve exact samples on read-back.
- Confirm the game loads typed maps, not the RGBA fallback, when maps.json exists.
- Confirm a world without maps.json still loads through the RGBA v2 path.
- Inspect several seeds for elevation-to-height agreement, broad connected mountain ranges, distinct peaks, foothills, lower basins and valleys, rocky/snowy mountain surfaces, river channels with water, lake basins with water, biome-specific materials, and exposed water sides. Compare the new 256x256 elevation and mountain-strength maps to a pre-change map: the large-scale silhouette must visibly change, not only the surface materials.
- After rebuilding the game, press Generate World again (or use a new seed) to replace the saved PNG and maps. Existing generated worlds do not update automatically when the executable changes.
- Compare the regenerated elevation map and in-game horizon against a pre-change world. Confirm the mountain ranges have visibly broader massifs, higher ridges, more distinct peaks, foothill transitions and basin lows; unchanged silhouette means the terrain-shaping stage has not met acceptance.
- Confirm map coordinates remain X east, Z south and pixel (0,0) remains world (0,0); no resampling is introduced.
- Confirm invalid/missing required typed maps fail clearly without partially replacing the active world.

## Report

Record the exact configure/build/test commands, pass/fail counts, any pre-existing failures, and screenshots or map samples for the visual checks. Do not mark this task complete until the game has been launched with a newly generated map set.
