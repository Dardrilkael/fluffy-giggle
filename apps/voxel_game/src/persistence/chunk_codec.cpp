#include "persistence/chunk_codec.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <string>
#include <utility>

namespace voxel::persistence {
namespace {

constexpr std::size_t kBlockCount = static_cast<std::size_t>(kBlocksPerColumn);
constexpr std::size_t kMaxRleBytes = kBlockCount * 4u;
constexpr std::size_t kMaxPayloadBytes = kMaxRleBytes + kChunkMetadataBytes;

[[nodiscard]] ws::core::unexpected<ws::core::Error> fail(
    ChunkCodecError code, std::string message) {
  return ws::core::fail(static_cast<std::int32_t>(code),
                        "voxel.chunk_codec", std::move(message));
}

[[nodiscard]] std::uint16_t read_u16(
    std::span<const std::uint8_t> bytes, std::size_t offset) {
  return static_cast<std::uint16_t>(bytes[offset]) |
         static_cast<std::uint16_t>(
             static_cast<std::uint16_t>(bytes[offset + 1]) << 8u);
}

[[nodiscard]] std::uint32_t read_u32(
    std::span<const std::uint8_t> bytes, std::size_t offset) {
  return static_cast<std::uint32_t>(bytes[offset]) |
         (static_cast<std::uint32_t>(bytes[offset + 1]) << 8u) |
         (static_cast<std::uint32_t>(bytes[offset + 2]) << 16u) |
         (static_cast<std::uint32_t>(bytes[offset + 3]) << 24u);
}

void append_u8(std::vector<std::uint8_t>& out, std::uint8_t value) {
  out.push_back(value);
}

void append_u16(std::vector<std::uint8_t>& out, std::uint16_t value) {
  out.push_back(static_cast<std::uint8_t>(value & 0xffu));
  out.push_back(static_cast<std::uint8_t>(value >> 8u));
}

void append_u32(std::vector<std::uint8_t>& out, std::uint32_t value) {
  out.push_back(static_cast<std::uint8_t>(value & 0xffu));
  out.push_back(static_cast<std::uint8_t>((value >> 8u) & 0xffu));
  out.push_back(static_cast<std::uint8_t>((value >> 16u) & 0xffu));
  out.push_back(static_cast<std::uint8_t>((value >> 24u) & 0xffu));
}

// CRC-32/ISO-HDLC: reflected polynomial, all-one initial/final XOR. This is
// spelled out in FORMAT.md so independent readers need no native ws code.
[[nodiscard]] std::uint32_t crc32(std::span<const std::uint8_t> bytes) {
  std::uint32_t crc = 0xffffffffu;
  for (const std::uint8_t byte : bytes) {
    crc ^= byte;
    for (int bit = 0; bit < 8; ++bit) {
      const std::uint32_t mask =
          0u - static_cast<std::uint32_t>(crc & 1u);
      crc = (crc >> 1u) ^ (0xedb88320u & mask);
    }
  }
  return crc ^ 0xffffffffu;
}

struct Header {
  ChunkEncoding encoding = ChunkEncoding::palette;
  std::uint8_t bits_per_index = 0;
  std::uint16_t palette_count = 0;
  std::int32_t chunk_x = 0;
  std::int32_t chunk_z = 0;
  std::uint32_t generator_version = 0;
  std::uint32_t content_version = 0;
  std::uint32_t block_payload_bytes = 0;
  std::uint32_t payload_bytes = 0;
};

[[nodiscard]] constexpr std::uint8_t bits_for_palette(
    std::size_t palette_count) {
  std::uint8_t bits = 0;
  std::size_t capacity = 1;
  while (capacity < palette_count) {
    capacity <<= 1u;
    ++bits;
  }
  return bits;
}

[[nodiscard]] constexpr std::size_t packed_bytes(
    std::size_t block_count, std::uint8_t bits) {
  return (block_count * static_cast<std::size_t>(bits) + 7u) / 8u;
}

[[nodiscard]] ws::core::Result<Header> parse_header(
    std::span<const std::uint8_t> bytes) {
  if (bytes.size() < kChunkHeaderBytes) {
    return fail(ChunkCodecError::truncated, "chunk header is truncated");
  }
  if (bytes[0] != 'V' || bytes[1] != 'X' || bytes[2] != 'C' ||
      bytes[3] != 'H') {
    return fail(ChunkCodecError::bad_magic, "chunk magic is not VXCH");
  }
  if (read_u16(bytes, 4) != kChunkFormatVersion) {
    return fail(ChunkCodecError::unsupported_version,
                "chunk format version is unsupported");
  }
  if (read_u16(bytes, 6) != kChunkHeaderBytes) {
    return fail(ChunkCodecError::invalid_header,
                "chunk header size does not match format v1");
  }
  if (read_u16(bytes, 28) != kChunkSizeX ||
      read_u16(bytes, 30) != kWorldHeight ||
      read_u16(bytes, 32) != kChunkSizeZ) {
    return fail(ChunkCodecError::invalid_dimensions,
                "chunk dimensions do not match the selected 16x128x16 layout");
  }
  if (read_u16(bytes, 34) != 0u) {
    return fail(ChunkCodecError::invalid_header,
                "chunk reserved header bits are nonzero");
  }

  Header header;
  const auto encoding = bytes[8];
  if (encoding > static_cast<std::uint8_t>(ChunkEncoding::rle)) {
    return fail(ChunkCodecError::invalid_header,
                "chunk block encoding is unknown");
  }
  header.encoding = static_cast<ChunkEncoding>(encoding);
  header.bits_per_index = bytes[9];
  header.palette_count = read_u16(bytes, 10);
  header.chunk_x = std::bit_cast<std::int32_t>(read_u32(bytes, 12));
  header.chunk_z = std::bit_cast<std::int32_t>(read_u32(bytes, 16));
  header.generator_version = read_u32(bytes, 20);
  header.content_version = read_u32(bytes, 24);
  header.block_payload_bytes = read_u32(bytes, 36);
  const std::uint32_t metadata_bytes = read_u32(bytes, 40);
  header.payload_bytes = read_u32(bytes, 44);

  if (metadata_bytes != kChunkMetadataBytes) {
    return fail(ChunkCodecError::invalid_metadata,
                "chunk column-metadata length is invalid");
  }
  if (header.payload_bytes > kMaxPayloadBytes) {
    return fail(ChunkCodecError::invalid_header,
                "chunk payload length exceeds the bounded v1 maximum");
  }
  const std::size_t total_bytes = kChunkHeaderBytes + header.payload_bytes;
  if (bytes.size() < total_bytes) {
    return fail(ChunkCodecError::truncated, "chunk payload is truncated");
  }
  if (bytes.size() > total_bytes) {
    return fail(ChunkCodecError::trailing_bytes,
                "chunk payload has trailing bytes");
  }

  std::size_t expected_payload = 0;
  if (header.encoding == ChunkEncoding::palette) {
    if (header.palette_count == 0 || header.palette_count > 256) {
      return fail(ChunkCodecError::invalid_palette,
                  "palette entry count is outside 1..256");
    }
    const auto expected_bits = bits_for_palette(header.palette_count);
    if (header.bits_per_index != expected_bits) {
      return fail(ChunkCodecError::invalid_palette,
                  "palette bit width is not canonical");
    }
    const std::size_t expected_blocks =
        packed_bytes(kBlockCount, expected_bits);
    if (header.block_payload_bytes != expected_blocks) {
      return fail(ChunkCodecError::invalid_block_data,
                  "packed block payload length is invalid");
    }
    expected_payload = static_cast<std::size_t>(header.palette_count) +
                       expected_blocks + kChunkMetadataBytes;
  } else {
    if (header.palette_count != 0 || header.bits_per_index != 0) {
      return fail(ChunkCodecError::invalid_palette,
                  "RLE chunks must not carry a palette");
    }
    if (header.block_payload_bytes == 0 ||
        header.block_payload_bytes > kMaxRleBytes ||
        header.block_payload_bytes % 4u != 0u) {
      return fail(ChunkCodecError::invalid_block_data,
                  "RLE block payload length is invalid");
    }
    expected_payload = static_cast<std::size_t>(header.block_payload_bytes) +
                       kChunkMetadataBytes;
  }
  if (header.payload_bytes != expected_payload) {
    return fail(ChunkCodecError::invalid_header,
                "chunk payload length disagrees with its encoding");
  }

  const std::uint32_t expected_header_crc =
      crc32(bytes.subspan(0, 52));
  if (read_u32(bytes, 52) != expected_header_crc) {
    return fail(ChunkCodecError::checksum_mismatch,
                "chunk header checksum mismatch");
  }
  const std::uint32_t expected_payload_crc = crc32(
      bytes.subspan(kChunkHeaderBytes, header.payload_bytes));
  if (read_u32(bytes, 48) != expected_payload_crc) {
    return fail(ChunkCodecError::checksum_mismatch,
                "chunk payload checksum mismatch");
  }
  return header;
}

[[nodiscard]] std::uint8_t packed_index(std::span<const std::uint8_t> packed,
                                        std::size_t index,
                                        std::uint8_t bits) {
  if (bits == 0) return 0;
  const std::size_t bit_offset = index * bits;
  const std::size_t byte_offset = bit_offset / 8u;
  const unsigned shift = static_cast<unsigned>(bit_offset % 8u);
  const std::uint16_t window =
      shift + bits <= 8u
          ? packed[byte_offset]
          : static_cast<std::uint16_t>(packed[byte_offset]) |
                static_cast<std::uint16_t>(
                    static_cast<std::uint16_t>(packed[byte_offset + 1]) << 8u);
  return static_cast<std::uint8_t>(
      (window >> shift) & ((1u << bits) - 1u));
}

}  // namespace

ws::core::Result<std::vector<std::uint8_t>> encode_chunk(
    const Chunk& chunk, ChunkEncodeStats* stats) {
  if (chunk.blocks.size() != kBlockCount) {
    return fail(ChunkCodecError::invalid_chunk,
                "chunk block storage is not exactly 16x128x16 cells");
  }
  for (const Block block : chunk.blocks) {
    if (block >= Block::count_) {
      return fail(ChunkCodecError::invalid_chunk,
                  "chunk contains an invalid block ID");
    }
  }
  for (const ColumnMetadata& column : chunk.columns) {
    if (column.biome >= Biome::count_) {
      return fail(ChunkCodecError::invalid_chunk,
                  "chunk contains an invalid biome ID");
    }
  }

  // First-appearance palette order is deterministic and preserves the common
  // air-first encoding without depending on enum ordering or a hash map.
  std::array<std::int16_t, 256> palette_lookup{};
  palette_lookup.fill(-1);
  std::vector<std::uint8_t> palette;
  for (const Block block : chunk.blocks) {
    const auto id = static_cast<std::uint8_t>(block);
    if (palette_lookup[id] >= 0) continue;
    palette_lookup[id] = static_cast<std::int16_t>(palette.size());
    palette.push_back(id);
  }
  const auto bits = bits_for_palette(palette.size());
  std::vector<std::uint8_t> packed;
  packed.reserve(packed_bytes(kBlockCount, bits));
  std::uint32_t accumulator = 0;
  unsigned available_bits = 0;
  for (const Block block : chunk.blocks) {
    if (bits == 0) break;
    const auto id = static_cast<std::uint8_t>(block);
    accumulator |= static_cast<std::uint32_t>(palette_lookup[id])
                   << available_bits;
    available_bits += bits;
    while (available_bits >= 8u) {
      packed.push_back(static_cast<std::uint8_t>(accumulator & 0xffu));
      accumulator >>= 8u;
      available_bits -= 8u;
    }
  }
  if (available_bits != 0u) {
    packed.push_back(static_cast<std::uint8_t>(accumulator & 0xffu));
  }

  std::vector<std::uint8_t> rle;
  std::size_t offset = 0;
  while (offset < kBlockCount) {
    const auto id = static_cast<std::uint8_t>(chunk.blocks[offset]);
    std::size_t end = offset + 1;
    while (end < kBlockCount && chunk.blocks[end] == chunk.blocks[offset]) {
      ++end;
    }
    const auto length = static_cast<std::uint16_t>(end - offset);
    append_u8(rle, id);
    append_u8(rle, 0);
    append_u16(rle, length);
    offset = end;
  }

  ChunkEncodeStats measured;
  measured.palette_candidate_bytes =
      palette.size() + packed.size() + kChunkMetadataBytes;
  measured.rle_candidate_bytes = rle.size() + kChunkMetadataBytes;
  measured.selected = measured.palette_candidate_bytes <=
                              measured.rle_candidate_bytes
                          ? ChunkEncoding::palette
                          : ChunkEncoding::rle;
  if (stats != nullptr) *stats = measured;

  std::vector<std::uint8_t> payload;
  if (measured.selected == ChunkEncoding::palette) {
    payload.reserve(measured.palette_candidate_bytes);
    payload.insert(payload.end(), palette.begin(), palette.end());
    payload.insert(payload.end(), packed.begin(), packed.end());
  } else {
    payload.reserve(measured.rle_candidate_bytes);
    payload.insert(payload.end(), rle.begin(), rle.end());
  }
  for (const ColumnMetadata& column : chunk.columns) {
    append_u8(payload, static_cast<std::uint8_t>(column.biome));
    append_u8(payload, column.feature_flags);
  }

  const std::uint32_t block_payload_bytes =
      measured.selected == ChunkEncoding::palette
          ? static_cast<std::uint32_t>(packed.size())
          : static_cast<std::uint32_t>(rle.size());
  const std::uint16_t encoded_palette_count =
      measured.selected == ChunkEncoding::palette
          ? static_cast<std::uint16_t>(palette.size())
          : 0;
  const std::uint8_t encoded_bits =
      measured.selected == ChunkEncoding::palette ? bits : 0;

  std::vector<std::uint8_t> out;
  out.reserve(kChunkHeaderBytes + payload.size());
  append_u8(out, 'V');
  append_u8(out, 'X');
  append_u8(out, 'C');
  append_u8(out, 'H');
  append_u16(out, kChunkFormatVersion);
  append_u16(out, static_cast<std::uint16_t>(kChunkHeaderBytes));
  append_u8(out, static_cast<std::uint8_t>(measured.selected));
  append_u8(out, encoded_bits);
  append_u16(out, encoded_palette_count);
  append_u32(out, static_cast<std::uint32_t>(chunk.coord.x));
  append_u32(out, static_cast<std::uint32_t>(chunk.coord.z));
  append_u32(out, chunk.generator_version);
  append_u32(out, chunk.content_version);
  append_u16(out, static_cast<std::uint16_t>(kChunkSizeX));
  append_u16(out, static_cast<std::uint16_t>(kWorldHeight));
  append_u16(out, static_cast<std::uint16_t>(kChunkSizeZ));
  append_u16(out, 0);
  append_u32(out, block_payload_bytes);
  append_u32(out, static_cast<std::uint32_t>(kChunkMetadataBytes));
  append_u32(out, static_cast<std::uint32_t>(payload.size()));
  append_u32(out, crc32(payload));
  append_u32(out, crc32(std::span<const std::uint8_t>(out.data(), 52)));
  out.insert(out.end(), payload.begin(), payload.end());
  return out;
}

ws::core::Result<Chunk> decode_chunk(std::span<const std::uint8_t> bytes) {
  auto parsed = parse_header(bytes);
  if (!parsed) {
    return ws::core::unexpected<ws::core::Error>(std::move(parsed.error()));
  }
  const Header& header = *parsed;
  const auto payload = bytes.subspan(kChunkHeaderBytes, header.payload_bytes);
  const std::size_t palette_bytes =
      header.encoding == ChunkEncoding::palette ? header.palette_count : 0u;
  const auto block_bytes = payload.subspan(palette_bytes,
                                           header.block_payload_bytes);
  const auto metadata = payload.subspan(palette_bytes +
                                        header.block_payload_bytes);

  std::array<std::uint8_t, 256> palette{};
  if (header.encoding == ChunkEncoding::palette) {
    std::array<bool, 256> seen{};
    for (std::size_t i = 0; i < header.palette_count; ++i) {
      const std::uint8_t id = payload[i];
      if (id >= static_cast<std::uint8_t>(Block::count_) || seen[id]) {
        return fail(ChunkCodecError::invalid_palette,
                    "palette contains an invalid or duplicate block ID");
      }
      seen[id] = true;
      palette[i] = id;
    }
    for (std::size_t i = 0; i < kBlockCount; ++i) {
      if (packed_index(block_bytes, i, header.bits_per_index) >=
          header.palette_count) {
        return fail(ChunkCodecError::invalid_block_data,
                    "packed block index is outside the palette");
      }
    }
    const unsigned used_bits = static_cast<unsigned>(
        (kBlockCount * header.bits_per_index) % 8u);
    if (used_bits != 0u && !block_bytes.empty()) {
      const auto valid_mask = static_cast<std::uint8_t>(
          (1u << used_bits) - 1u);
      if ((block_bytes.back() & static_cast<std::uint8_t>(~valid_mask)) != 0u) {
        return fail(ChunkCodecError::invalid_block_data,
                    "packed block padding bits are nonzero");
      }
    }
  } else {
    std::size_t total = 0;
    int previous_id = -1;
    for (std::size_t i = 0; i < block_bytes.size(); i += 4) {
      const std::uint8_t id = block_bytes[i];
      const std::uint16_t length = read_u16(block_bytes, i + 2);
      if (id >= static_cast<std::uint8_t>(Block::count_)) {
        return fail(ChunkCodecError::invalid_block_data,
                    "RLE run contains an invalid block ID");
      }
      if (block_bytes[i + 1] != 0u || length == 0u ||
          static_cast<int>(id) == previous_id) {
        return fail(ChunkCodecError::invalid_block_data,
                    "RLE runs are not in canonical form");
      }
      if (length > kBlockCount - total) {
        return fail(ChunkCodecError::invalid_block_data,
                    "RLE runs exceed the chunk block count");
      }
      total += length;
      previous_id = id;
    }
    if (total != kBlockCount) {
      return fail(ChunkCodecError::invalid_block_data,
                  "RLE runs do not cover the chunk exactly");
    }
  }

  for (std::size_t i = 0; i < metadata.size(); i += 2) {
    if (metadata[i] >= static_cast<std::uint8_t>(Biome::count_)) {
      return fail(ChunkCodecError::invalid_metadata,
                  "column metadata contains an invalid biome ID");
    }
  }

  // Every wire-controlled size, checksum, palette/index/run and metadata value
  // is valid before this constructor allocates the fixed-size block storage.
  Chunk decoded{ws::world::ChunkCoord{header.chunk_x, header.chunk_z}};
  decoded.generator_version = header.generator_version;
  decoded.content_version = header.content_version;
  if (header.encoding == ChunkEncoding::palette) {
    for (std::size_t i = 0; i < kBlockCount; ++i) {
      decoded.blocks[i] = static_cast<Block>(
          palette[packed_index(block_bytes, i, header.bits_per_index)]);
    }
  } else {
    std::size_t output = 0;
    for (std::size_t i = 0; i < block_bytes.size(); i += 4) {
      const auto id = static_cast<Block>(block_bytes[i]);
      const std::uint16_t length = read_u16(block_bytes, i + 2);
      std::fill_n(decoded.blocks.begin() + static_cast<std::ptrdiff_t>(output),
                  length, id);
      output += length;
    }
  }
  for (std::size_t i = 0; i < decoded.columns.size(); ++i) {
    decoded.columns[i] = ColumnMetadata{
        static_cast<Biome>(metadata[i * 2]), metadata[i * 2 + 1]};
  }
  return decoded;
}

}  // namespace voxel::persistence
