# RGBA terrain data-map formats

R/G remain the 16-bit elevation field in every version.

## v1 (legacy)
B is the material byte. A stores a three-bit biome ID and five feature/water
bits. Existing v1 metadata remains supported.

## v2 (plan-based generator)
B bits 0..3 store one of 15 surface materials. B bits 4..7 store forest,
mountain, river and lake flags. A stores the full 8-bit biome ID. The default
world plan uses ID 0 for ocean and IDs 8..27 for its 20 detailed land biomes.
IDs 1..7 are deliberately left untouched for the legacy v1 biome meanings,
so previously saved maps remain semantically compatible. The plan therefore
defines 21 biome types and 15 surface materials.

Logical feature flags restored into voxel metadata remain 0x08, 0x10, 0x20
and 0x40. Ocean water is inferred from biome ID 0; inland water is inferred
from river/lake flags. No extra image or spatial resampling is used.

## Typed multi-map output

The current `WorldSampler` can additionally produce a set of independent
typed rasters alongside the compatible RGBA v2 terrain image:

- Continuous quantities use normalized unsigned 16-bit grayscale PNGs.
  Their physical decode ranges and transforms are stored in
  `worlds/generated-world/maps/maps.json`.
- Signed terrain-change maps use unsigned 16-bit storage with a midpoint
  encoding: 0 elevation change is represented by 32768; the manifest supplies
  the symmetric minimum and maximum used for decoding.
- Categorical IDs and bit flags use raw unsigned 8-bit grayscale PNGs.
- Watershed identifiers use a separate row-major uint32 little-endian binary
  raster, preserving identifiers that exceed 255.

The typed rasters are the authoritative input to new voxel-world builds.
The game decodes elevation into voxel column heights, uses mountain strength
and local slope for exposed rock/snow, carves inland channels and lake basins,
places water up to the mapped surface, and selects characteristic biome
surface materials. RGBA v2 remains a compatibility export and fallback for
older worlds that do not contain maps.json.
