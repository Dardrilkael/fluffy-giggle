# Validate typed multi-map and native 16-bit PNG export

Branch: `feature/ai-terrain-generator-poc`

This task validates the new typed terrain-map collection and native grayscale16
PNG support. Do not add AI features. Do not change the existing RGBA v2 format
or game importer.

## Implemented output

Normal voxel-game generation should still write:

- `worlds/generated-world/terrain.png`
- `worlds/generated-world/terrain.rgba-terrain`
- the existing 20 preview diagnostics

It should additionally write:

`worlds/generated-world/maps/`

### 15 native 16-bit grayscale PNGs

- `elevation.png`
- `temperature.png`
- `humidity.png`
- `precipitation.png`
- `orographic-lift.png`
- `rain-shadow.png`
- `ocean-moisture.png`
- `flow-accumulation.png`
- `river-strength.png`
- `lake-depth.png`
- `river-influence.png`
- `mountain-peak-distance.png`
- `hydraulic-erosion-delta.png`
- `thermal-erosion-delta.png`
- `fluvial-terrain-delta.png`

Each must have PNG IHDR bit-depth 16 and color-type 0 (grayscale).

### 9 exact 8-bit categorical grayscale PNGs

- `ocean-mask.png`
- `biome-id.png`
- `ecosystem-id.png`
- `material-id.png`
- `feature-flags.png`
- `drainage-direction.png`
- `stream-order.png`
- `river-class.png`
- `lake-mask.png`

Each must have IHDR bit-depth 8 and color-type 0. Values must be raw IDs/flags,
not colorized or normalized for display.

### 32-bit basin IDs and manifest

- `watershed-ids.u32le`: row-major uint32 little-endian values.
- `maps.json`: parses as JSON and describes all 25 outputs, image dimensions,
  world origin/axis convention, world-unit pixel scale, units, bit depth,
  encoding transform and physical decode ranges.

Current game map is 256x256 at one world-coordinate unit per pixel. A physical
metres-per-unit conversion is not assigned yet. Larger resolutions,
multi-resolution maps and tiled/streamed world loading are explicitly not part
of this task.

## Build and automated tests (Windows PowerShell)

Run from repository root:

```powershell
cmake --preset experiments-debug
cmake --build build/debug --target test_image test_rgba_terrain_core
ctest --test-dir build/debug -R "^(image|rgba_terrain_core)$" --output-on-failure

cmake --preset vs-debug
cmake --build build/vs-debug --config Debug --target voxel_game test_voxel_terrain_import
ctest --test-dir build/vs-debug -C Debug -R "^voxel_terrain_import$" --output-on-failure
```

If the preset/target names differ in the current checkout, inspect the existing
CMake presets and report the exact valid commands rather than silently skipping
a target.

## Runtime output validation

Run the game, generate/regenerate a world, and inspect
`worlds/generated-world/maps/`.

Use Python's standard library to validate PNG headers. For PNG file bytes,
bit depth is byte 24 and color type is byte 25:

- Every continuous map listed above: byte 24 = 16, byte 25 = 0.
- Every categorical map listed above: byte 24 = 8, byte 25 = 0.
- All PNGs are 256x256 (IHDR width/height are big-endian uint32 at bytes 16-23).
- `maps.json` parses with `python -m json.tool` and declares exactly 25 layers.

Validate watershed data:

- File size is exactly 256 * 256 * 4 bytes.
- Decode with `struct.unpack('<I', ...)`; all expected land cells have stable
  nonzero watershed IDs and ocean/outlet semantics match the generator.
- No host-endian reinterpretation is used.

Validate data integrity:

- Run the new `load_gray16_png_file` round-trip tests and verify exact 16-bit
  sample preservation including 0x0000, 0x0001, 0x1234, 0x7FFF, 0x8000, 0xFFFF.
- Check a selection of `maps/elevation.png` pixels decode to the same packed
  uint16 height as R/G in `terrain.png`.
- Check biome and material categorical maps exactly match A and B-low-nibble
  in `terrain.png`; feature flags match the sampler's logical raw flags.
- Confirm split-region typed-map tests pass (elevation, temperature and
  watershed IDs match full-world output).
- Confirm signed terrain deltas use midpoint 32768 for zero and manifest
  min/max values match the normalized encoding.
- Confirm flow accumulation's manifest declares log1p or linear encoding
  according to the actual fallback/grid path.

Compatibility checks:

- `terrain.png` is still 8-bit RGBA v2 with R/G elevation packing, B material
  and flags, A biome ID.
- `terrain.rgba-terrain` remains valid and unchanged in meaning.
- `import_png_map` still reads only the RGBA v2 PNG and sidecar; extra data
  maps do not participate in voxel reconstruction.
- Run `voxel_terrain_import`.

## Report back

Report exact commit/branch, commands and pass/fail counts; list the generated
map files and their IHDR formats; confirm JSON and watershed sizes; compare
sample data values against RGBA v2; include any pre-existing failures exactly
as observed. Do not tune terrain/hydrology parameters to make tests pass.

After validation is complete and committed, remove this temporary task file
in the validation commit.
