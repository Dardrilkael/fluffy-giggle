# T3.1 — versioned VXCH chunk codec

Date: 2026-12-09
Task: `docs/VOXEL_GAME_PRODUCTION_PLAN.md` Phase 3, T3.1
Status: implementation, focused verification and complete Debug gate passed; ready for delivery

## Scope and ownership

Implemented the app-owned chunk codec in:

- `apps/voxel_game/src/persistence/chunk_codec.hpp`
- `apps/voxel_game/src/persistence/chunk_codec.cpp`
- `apps/voxel_game/tests/test_chunk_codec.cpp`

The stable byte contract is `libs/world/FORMAT.md`, as required by the plan.
`ws::world` remains a header-only, core-only generic storage library. It does
not expose block IDs, biome IDs, the codec, file I/O or a persistence API. The
voxel application owns those content meanings and the implementation.

T3.1 deliberately does **not** connect the codec to live gameplay. Region
containers, saved-first streaming, save revision/adoption policy, asynchronous
writes, quarantine, session JSON and world-management UI remain T3.2–T3.7.
Editing and quitting still loses player edits.

No third-party dependency, binary fixture, generated package or archive was
added. All golden data is C++ source text.

## Wire decisions

VXCH version 1 uses a fixed 56-byte header with explicit little-endian fields:

- `VXCH` magic, format version 1 and header size 56;
- palette/RLE encoding, canonical palette width and entry count;
- signed 32-bit chunk X/Z;
- generator and content versions;
- exact 16×128×16 dimensions and zero reserved fields;
- block-stream, metadata and whole-payload lengths;
- CRC-32 of the payload and CRC-32 of header bytes 0..51.

The payload contains 32,768 block cells and 256 `(biome u8, feature_flags u8)`
pairs. Cell and metadata order is the existing `Chunk` storage order, spelled
out in `FORMAT.md`; no native struct layout is serialized.

The format excludes revisions, dirty flags, lifecycle, mesh-job masks, CPU/GPU
meshes and rebuildable lighting. A decoded chunk therefore has default owner
state. T3.3 must explicitly adopt it into a world and establish compatibility
policy; the codec does not silently regenerate unsupported data.

CRC is CRC-32/ISO-HDLC with reflected polynomial `0xEDB88320`, initial/final XOR
`0xFFFFFFFF` and check value `0xCBF43926` for `123456789`. It detects accidental
corruption; it is not authentication.

## Palette and measured RLE selection

Palette entries are raw block IDs in deterministic first-appearance order. The
width is the smallest `b` for which `2^b >= palette_count`; one entry uses zero
bits. Indices are continuous and LSB-first across byte boundaries. The decoder
requires unique valid IDs, canonical width, exact packed length and in-range
indices.

The encoder also constructs canonical four-byte RLE runs: raw block ID, zero
reserved byte and nonzero little-endian `u16` length. Adjacent equal-ID runs are
merged. RLE wins only when its complete payload is strictly smaller; a tie uses
palette. Candidate sizes exclude the common 56-byte header and include column
metadata.

| Content | Palette candidate | RLE candidate | Selected | Complete record |
|---|---:|---:|---|---:|
| Air | 513 bytes | 516 bytes | Palette | 569 bytes |
| Dense stone | 513 bytes | 516 bytes | Palette | 569 bytes |
| Alternating air/stone | 4,610 bytes | 131,584 bytes | Palette | 4,666 bytes |
| Two 16,384-cell strata | 4,610 bytes | 520 bytes | RLE | 576 bytes |

This is the measured-wins evaluation requested by the plan. Uniform columns
benefit from a zero-bit palette; multi-block long strata can benefit from RLE.
The codec does not assume RLE is always smaller.

## Bounded decoding

`decode_chunk` performs these checks before constructing `Chunk` storage:

1. complete header, magic, supported version, dimensions and reserved fields;
2. exact encoding-specific lengths, bounded payload maximum, truncation and
   trailing-byte rejection;
3. header and payload CRC verification;
4. valid unique palette IDs and every packed index, or every RLE ID, reserved
   byte, nonzero run, canonical adjacency and exact 32,768-cell total;
5. every stored biome ID.

Only then does it allocate the fixed-size chunk and fill blocks/metadata in a
second pass. Wire lengths never request an unbounded allocation. Signed header
coordinates are recovered with `std::bit_cast<std::int32_t>` rather than native
struct serialization.

`encode_chunk` returns `Result` errors for wrong block-storage size and invalid
block/biome IDs. `ChunkEncodeStats` exposes both measured candidates and the
selection for tests and later persistence diagnostics.

## Golden and malformed-input coverage

Four independently computed text-defined vectors pin exact header and payload
bytes:

- default-version air at `(0,0)`;
- dense stone at `(-1,2)`, generator/content version `2/1`;
- alternating air/stone at `(-2,-3)`, including one-bit packing;
- two-run RLE strata at `(4,-5)`.

The test-only text notation uses hex bytes and `XX*count` repetition, avoiding
large binary fixtures. An independent test-side CRC helper repairs checksums
after semantic mutations so those tests reach the intended validator rather
than failing CRC first.

Coverage includes:

- exact encode and decode golden bytes;
- deterministic repeated encoding;
- air/dense/mixed/RLE content and negative coordinates;
- every valid block and biome, all feature-flag byte values, generator/content
  versions and a non-byte-aligned five-bit palette;
- preservation of default revision/dirty/lifecycle/meshing state on decode;
- wrong in-memory block count and invalid block/biome encode refusal;
- bad magic, unsupported version, wrong header size/dimensions/reserved fields,
  unknown encoding and overflow-sized declarations;
- invalid metadata/block/packed lengths and trailing bytes;
- payload/header checksum corruption;
- empty/duplicate/invalid/noncanonical palettes and out-of-range indices;
- invalid RLE IDs, reserved bytes, zero lengths, adjacent equal runs,
  undercoverage, overcoverage and unexpected palette fields;
- invalid metadata biome IDs;
- every truncated prefix of the 569-byte air record, plus truncation throughout
  the mixed palette/packed/metadata record.

Final focused result: **11/11 test cases and 2,253/2,253 assertions passed**.

## Development failures and corrections

The initial test build failed on an MSVC `auto&&` range over a mixed-type
initializer list (`C3535`). The truncation cut list became an explicit
`std::vector<std::size_t>`.

The first game-target compile exposed the app's missing private `src` include
path for the new nested source (`C1083`). `voxel_game` now has that private
include directory, matching its test targets. No include or dependency was made
public.

The first golden run failed three cases. Independent recomputation showed that
the hand-carried alternating vector used `55`, whereas air-first `0,1,0,1,...`
LSB-first indices encode as `AA`; its payload/header CRCs were recomputed. The
air vector's content-version bytes and header CRC were also corrected to the
intended default `0/0` identity. `FORMAT.md` now includes the `AA` example.
Dense and RLE vectors passed unchanged.

The first out-of-range-index setup selected RLE because three runs (524 bytes)
legitimately beat its palette (8,707 bytes). The fixture was changed to repeat
three block IDs throughout the chunk so it exercises the intended two-bit
palette path, with an explicit palette-selection assertion.

One later game relink failed with `LNK1168` because Windows could not open
`voxel_game.exe` for writing. A process check found no remaining `voxel_game`
process; the same serialized build then linked successfully. No source or
build-rule workaround was used for that transient lock.

## Focused commands and results

Final focused build (after automatic CMake regeneration):

```powershell
. ./tools/dev-shell.ps1; cmake --build --preset debug --target test_voxel_chunk_codec voxel_game -- -j1
```

Result: `test_voxel_chunk_codec` and `voxel_game` compiled and linked.

Focused CTest:

```powershell
. ./tools/dev-shell.ps1; ctest --preset debug -R '^voxel_chunk_codec$' --output-on-failure
```

Result: **1/1 passed**, 0.07 seconds for the test, 0.21 seconds total CTest time.

Direct assertion count:

```powershell
& ./build/debug/bin/test_voxel_chunk_codec.exe
```

Result: **11 test cases, 2,253 assertions, all passed**.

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

Result: **2,485/2,485 tests passed**, zero failed, in 3,026.09 seconds.
`check_deps` passed in 6.15 seconds as test 1. The complete suite exited with
code 0; no test was skipped. No test output or source was changed to obtain
this result.

## Documentation and exclusions

Updated:

- `libs/world/FORMAT.md` and `libs/world/CLAUDE.md`;
- `apps/CLAUDE.md`;
- `apps/voxel_game/README.md` known limits;
- `apps/voxel_game/ARCHITECTURE.md`;
- `apps/voxel_game/VOXEL_ENGINE_ROADMAP.md`;
- `docs/VOXEL_GAME_PRODUCTION_PLAN.md` T3.1 entry;
- `apps/voxel_game/CMakeLists.txt` for the app source and focused test.

`apps/voxel_game/textures.rar` and `test_terrain_gen.cpp` are unrelated and must
remain untouched and uncommitted. Stage only explicit T3.1 paths.

## Open acceptance and follow-ups

- T3.2: atomic 32×32-chunk region files through `ws::settings::FileSystem`.
- T3.3: saved-first/save-only-edited streaming and explicit version policy.
- T3.4: bounded asynchronous snapshots/writes, autosave and recovery ordering.
- T3.5: live quarantine/regeneration and bounded fuzz sweeps.
- T3.6/T3.7: session/player state and world management.
- Phase 3 edit → quit → relaunch, interrupted-save and one-hour no-spike
  acceptance is not performed by this codec-only task.
- T2.8's continuously moving ten-minute walk, visual-seam, no-stall,
  bounded-moving-memory and declared-target-GPU gates remain open. The earlier
  120-second Radeon run stopped at a terrain wall and is not that evidence.

No hardware, long-running save, store, legal or device acceptance is claimed.
