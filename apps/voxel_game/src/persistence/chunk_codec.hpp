// T3.1: the app's versioned, CPU-only chunk wire codec. The stable byte
// contract lives in libs/world/FORMAT.md; no native struct or GPU data is
// serialized. Decoding validates sizes and checksums before allocating cells.

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include <ws/core/result.hpp>

#include "world.hpp"

namespace voxel::persistence {

inline constexpr std::uint16_t kChunkFormatVersion = 1;
inline constexpr std::size_t kChunkHeaderBytes = 56;
inline constexpr std::size_t kChunkMetadataBytes =
    static_cast<std::size_t>(kChunkSizeX) * kChunkSizeZ * 2u;

// Numeric values are part of the app-private API, not the wire format. The
// wire stores only ChunkEncoding's stable byte value and the version above.
enum class ChunkCodecError : std::int32_t {
  invalid_chunk = 1,
  truncated = 2,
  bad_magic = 3,
  unsupported_version = 4,
  invalid_header = 5,
  invalid_dimensions = 6,
  invalid_palette = 7,
  invalid_block_data = 8,
  invalid_metadata = 9,
  checksum_mismatch = 10,
  trailing_bytes = 11,
};

enum class ChunkEncoding : std::uint8_t {
  palette = 0,
  rle = 1,
};

struct ChunkEncodeStats {
  // Candidate sizes include their block payload, palette when applicable and
  // column metadata, but exclude the fixed header. The smaller encoding wins;
  // a tie selects palette for deterministic simplicity.
  std::size_t palette_candidate_bytes = 0;
  std::size_t rle_candidate_bytes = 0;
  ChunkEncoding selected = ChunkEncoding::palette;
};

[[nodiscard]] ws::core::Result<std::vector<std::uint8_t>> encode_chunk(
    const Chunk& chunk, ChunkEncodeStats* stats = nullptr);

[[nodiscard]] ws::core::Result<Chunk> decode_chunk(
    std::span<const std::uint8_t> bytes);

}  // namespace voxel::persistence
