# Voxel persistence wire formats — VXCH/VXRG version 1

Status: stable for the voxel application's Phase 3 persistence work.

`ws::world` owns generic chunk coordinates and lifecycle vocabulary, not block
IDs, terrain rules or file I/O. This document is the stable wire contract for
the app-owned codec in `apps/voxel_game/src/persistence/chunk_codec.*`. The
numeric meanings of block and biome IDs belong to that application's versioned
content tables. Region files in T3.2 embed complete VXCH byte strings; they do
not reinterpret native C++ objects.

## Rules

- Every integer is **little-endian**. Signed coordinates use 32-bit
  two's-complement representation.
- All offsets below are byte offsets from the start of one VXCH record. No
  native alignment, struct layout, pointer, enum size or endianness is stored.
- A version-1 record describes one horizontal 16×16 column, 128 cells high.
  Cells are section-major: lower Y=0..63 section first, upper Y=64..127 second;
  within a section X is fastest, then Z, then Y. There are exactly 32,768
  block cells.
- Column metadata follows the same X-fastest-then-Z order as `Chunk::columns`.
  Each of the 256 columns stores one biome byte and one feature-flags byte.
- Revisions, dirty flags, lifecycle, mesh-job masks, CPU/GPU meshes, lighting
  and other rebuildable/owner-thread state are not serialized.
- Readers reject unsupported newer versions rather than guessing or
  overwriting them. A changed chunk dimension requires a new format version.

## Fixed header (56 bytes)

| Offset | Size | Field | Version-1 requirement |
|---:|---:|---|---|
| 0 | 4 | magic | ASCII `VXCH` (`56 58 43 48`) |
| 4 | 2 | format version | `1` (`u16`) |
| 6 | 2 | header bytes | `56` (`u16`) |
| 8 | 1 | block encoding | `0` palette, `1` RLE |
| 9 | 1 | bits per palette index | Canonical width below; zero for RLE |
| 10 | 2 | palette entry count | `1..256` for palette; zero for RLE |
| 12 | 4 | chunk X | Signed `i32` |
| 16 | 4 | chunk Z | Signed `i32` |
| 20 | 4 | generator version | `u32`, opaque to this container |
| 24 | 4 | content version | `u32`, opaque to this container |
| 28 | 2 | dimension X | `16` |
| 30 | 2 | dimension Y | `128` |
| 32 | 2 | dimension Z | `16` |
| 34 | 2 | reserved | Zero |
| 36 | 4 | block payload bytes | Packed-index or RLE stream only |
| 40 | 4 | metadata payload bytes | Exactly `512` |
| 44 | 4 | payload bytes | Palette + block stream + metadata |
| 48 | 4 | payload checksum | CRC-32 of all payload bytes |
| 52 | 4 | header checksum | CRC-32 of header bytes `0..51` |

The payload starts at byte 56. For palette encoding it starts with the palette;
for RLE it starts directly with runs. Metadata is always the final 512 bytes.
The record ends immediately after metadata: trailing bytes are invalid inside
one VXCH record. A region container supplies the exact record span.

## Checksum

Both checksums use CRC-32/ISO-HDLC (the PNG/Ethernet CRC):

- reflected polynomial `0xEDB88320`;
- initial value `0xFFFFFFFF`;
- reflected input/output;
- final XOR `0xFFFFFFFF`;
- the standard check value for ASCII `123456789` is `0xCBF43926`.

The checksum detects truncation and accidental corruption. It is not a
cryptographic signature or an authentication mechanism. Readers verify the
header checksum and payload checksum before allocating block storage.

## Palette encoding (`encoding = 0`)

Palette entries are raw block-ID bytes in deterministic **first-appearance
order** while scanning cells in storage order. IDs must be valid for the
application's content version and may not repeat.

For `N` entries, the index width is the smallest `b` such that `2^b >= N`.
Thus one entry uses **zero bits**, 2 entries use 1 bit, 3–4 use 2 bits, and so
on through 256 entries at 8 bits. The packed stream contains exactly 32,768
unsigned palette indices:

- index zero first;
- each index occupies `b` consecutive bits, least-significant bit first;
- indices are packed continuously across byte boundaries;
- bit zero of each byte is consumed first;
- unused high bits of the final byte must be zero.

For example, alternating palette indices `0,1,0,1,...` at one bit per index
encode as `AA` (`10101010` in displayed binary), because the first zero occupies
bit zero and the following one occupies bit one.

The packed stream length is `ceil(32768 * b / 8)` bytes. A zero-bit, one-entry
palette therefore has an empty block stream and needs only its one palette
byte. Every decoded index must be less than `N`; readers reject nonzero
padding rather than accepting multiple canonical encodings.

## Run-length encoding (`encoding = 1`)

The RLE block stream is a sequence of four-byte runs:

| Run offset | Size | Field |
|---:|---:|---|
| 0 | 1 | Raw block ID (not a palette index) |
| 1 | 1 | Reserved, zero |
| 2 | 2 | Run length, `u16`, nonzero |

Runs cover exactly 32,768 cells in storage order. Their lengths may not
overflow that total. Adjacent runs must have different IDs; a canonical writer
merges equal adjacent cells into one run. The finite version-1 column means a
run never needs the full `u16` range.

The encoder computes both candidates and selects RLE **only when**

```text
RLE stream bytes + metadata bytes
  < palette bytes + packed-index bytes + metadata bytes
```

A tie selects palette. This makes RLE a measured size win rather than a second
unconditionally expanded format. Typical uniform columns prefer the zero-bit
palette; long strata with two or more block IDs can prefer RLE.

## Bounded, checked decoding

Before constructing a `Chunk`, the version-1 reader:

1. checks the complete header, magic, version, dimensions and reserved fields;
2. derives exact encoding lengths with bounded arithmetic and rejects trailing
   or truncated records;
3. verifies both checksums;
4. validates palette IDs/uniqueness, every packed index and final padding, or
   every RLE ID/run/reserved field/total;
5. validates every stored biome ID.

The largest possible palette record is bounded by 256 palette bytes + 32,768
index bytes + 512 metadata bytes + 56 header bytes. RLE is selected only when
smaller than the palette candidate, so accepted output never allocates the
theoretical 4-bytes-per-cell worst-case RLE expansion. Wire lengths never
control an unbounded allocation.

## VXRG region container — version 1 (T3.2)

The app-owned `persistence/region_store.*` groups up to 32×32 = 1,024 complete
VXCH records in one sparse `r.<region-x>.<region-z>.vxr` file. It adds no API or
implementation to `ws::world`. Chunk coordinates map through
`ws::world::floor_div`/`floor_mod` with divisor 32; slot order is X-fastest,
then Z (`slot = local-z * 32 + local-x`). Thus chunk `(-1,-1)` is region
`(-1,-1)`, slot 1023, while `(-32,-32)` is the same region's slot zero.

Every region integer is little-endian and signed region coordinates use
32-bit two's-complement representation. The fixed header is:

| Offset | Size | Field | Version-1 requirement |
|---:|---:|---|---|
| 0 | 4 | magic | ASCII `VXRG` (`56 58 52 47`) |
| 4 | 2 | format version | `1` (`u16`) |
| 6 | 2 | header bytes | `32` (`u16`) |
| 8 | 2 | region width in chunks | `32` |
| 10 | 2 | region depth in chunks | `32` |
| 12 | 4 | region X | Signed `i32`; must match the file name |
| 16 | 4 | region Z | Signed `i32`; must match the file name |
| 20 | 2 | directory entry count | `1024` |
| 22 | 2 | bytes per directory entry | `12` |
| 24 | 4 | payload bytes | Sum of all occupied VXCH record lengths |
| 28 | 4 | header/directory checksum | CRC-32 with this field zero |

The 12,288-byte directory begins at byte 32 and has one entry per slot. Each
entry is `offset u32`, `length u32`, `reserved u32`. An empty slot is all zero.
For an occupied slot, offset is absolute from the beginning of the file, length
is the complete VXCH record size, and reserved is zero. Records are contiguous
and ordered by increasing slot, with no gaps, overlap or out-of-order offsets.
The first record starts at byte 12,320. Declared payload length must equal the
sum of directory lengths and the actual file must end immediately after it;
short reads and trailing bytes are errors.

The header/directory checksum uses the same CRC-32/ISO-HDLC as VXCH over bytes
`0..12319`, with bytes `28..31` treated as zero during both writing and reading.
It protects slot offsets, lengths and region identity. Each embedded VXCH
record retains its own header and payload checksums. A reader also requires
the embedded chunk coordinates to agree with the region and slot; a directory
cannot redirect one chunk's identity onto another's bytes.

Version-1 region size is bounded by 134,811,680 bytes: the 12,320-byte
header/directory plus 1,024 times the largest accepted 131,640-byte VXCH record.
This is a defensive outer bound, not the normal size of palette-compressed
terrain. The whole-file `FileSystem::read` completes before this size can be
checked, so later streaming work must retain bounded region admission and may
not expose an unbounded allocation from directory lengths.

### Atomic update and corruption boundary

All read, write, rename, remove and existence operations go through
`ws::settings::FileSystem`. One writer owns each path. Saving validates every
existing record, rebuilds the complete region in canonical slot order while
copying untouched VXCH bytes verbatim, then calls `FileSystem::write`. That
seam writes sibling `<path>.tmp` and atomically renames it over the region.
A stale temporary file is removed before writing; cleanup is also attempted
after a failed write. A short write or failed rename leaves the previous valid
region byte-identical.

A load validates the requested embedded chunk, so an unrelated corrupt slot
does not prevent reading a healthy one. A save validates **all** old records
and refuses the whole update if any is corrupt, truncated, of unsupported
version or attached to the wrong coordinates. It never overwrites that evidence
with generated terrain. T3.3 connects saved-first reads to normal Play's worker
jobs; only a genuine missing record permits generation. T3.4 writes immutable
chunk snapshots through a dedicated single disk worker and preserves the same
VXCH/VXRG bytes and atomic replacement contract.

T3.5 adds an **opt-in** recovery handler to normal Play. Without that handler,
corruption and incompatible versions remain hard errors and are never
overwritten. With it, recoverable damage generates an immutable replacement on
a streamer worker and hands it to the dedicated disk worker. I/O failures are
never healed. The disk worker first rechecks whether a racing recovery already
installed a compatible target; if so, it preserves that target rather than
quarantining it again.

For a replacement, recovery encodes and validates the requested VXCH record,
retains independently decodable sibling records when the old directory is
trustworthy, assembles the complete canonical VXRG container and parses it
before commit. A malformed container salvages no records through untrusted
offsets. The original bytes remain available even in that case. Recovery stages
through `<region>.recover` (using the FileSystem's `<region>.recover.tmp`
temporary write), then chooses the first free path among `.corrupt`,
`.corrupt.1`, ... through a bounded 1,024-path probe. It atomically renames the
active region to quarantine, renames staging to active, and attempts to restore
the original if activation fails. A failed quarantine or rollback is reported;
there is no claim of transactionality across the two separate renames or of
process-interruption recovery between them. Ordinary autosave's temporary-file
replacement remains distinct from this recovery protocol.

The disk worker reloads the committed chunk and returns that owned result
before releasing the disk queue. The streamer must adopt that result directly,
not reread the region: another same-region recovery could otherwise replace it
between the handler return and the second read. Owner-world adoption occurs
only after this durable result succeeds. A recovered chunk retains generated
origin. One bounded owner-thread notification coalesces concurrent incidents;
it does not terminate play or discard unrelated healthy records.

## Compatibility policy

Generator and content versions identify the producer; they do not make an old
world automatically compatible with new terrain rules. The app's T3.3 source
requires both values to match its active world identity. A no-handler source
rejects a mismatch without writing; T3.5's explicit production recovery handler
quarantines and regenerates it, preserving the original evidence. No implicit
migration exists; a future supported migration must be explicit. No previous
production persistence release currently requires migration. A decoder itself
never silently replaces an unsupported record with generated terrain or
overwrites original bytes: replacement is a separate opt-in region-recovery
operation with the durable/quarantine protocol above.
