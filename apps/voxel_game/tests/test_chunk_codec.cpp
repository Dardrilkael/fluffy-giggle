#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "persistence/chunk_codec.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace {

using voxel::Biome;
using voxel::Block;
using voxel::Chunk;
using voxel::ColumnMetadata;
using voxel::persistence::ChunkCodecError;
using voxel::persistence::ChunkEncodeStats;
using voxel::persistence::ChunkEncoding;

// Text-only golden notation: each token is a hex byte, optionally followed by
// *decimal-repeat. This keeps large golden vectors source text, never assets.
[[nodiscard]] std::vector<std::uint8_t> golden(std::string_view text) {
  std::istringstream input{std::string(text)};
  std::vector<std::uint8_t> out;
  std::string token;
  while (input >> token) {
    const auto repeat = token.find('*');
    const auto byte_text = token.substr(0, repeat);
    const auto byte = static_cast<std::uint8_t>(
        std::stoul(byte_text, nullptr, 16));
    const std::size_t count = repeat == std::string::npos
                                  ? 1u
                                  : std::stoul(token.substr(repeat + 1));
    out.insert(out.end(), count, byte);
  }
  return out;
}

[[nodiscard]] std::vector<std::uint8_t> golden_air() {
  return golden(R"(
    56 58 43 48 01 00 38 00 00 00 01 00 00 00 00 00
    00 00 00 00 00 00 00 00 00 00 00 00 10 00 80 00
    10 00 00 00 00 00 00 00 00 02 00 00 01 02 00 00
    F6 BC 6E 8C 62 72 8D 1B
    00*513
  )");
}

[[nodiscard]] std::vector<std::uint8_t> golden_dense() {
  return golden(R"(
    56 58 43 48 01 00 38 00 00 00 01 00 FF FF FF FF
    02 00 00 00 02 00 00 00 01 00 00 00 10 00 80 00
    10 00 00 00 00 00 00 00 00 02 00 00 01 02 00 00
    95 D2 80 D2 19 F3 8A E2
    03 00*512
  )");
}

[[nodiscard]] std::vector<std::uint8_t> golden_mixed() {
  return golden(R"(
    56 58 43 48 01 00 38 00 00 01 02 00 FE FF FF FF
    FD FF FF FF 02 00 00 00 01 00 00 00 10 00 80 00
    10 00 00 00 00 10 00 00 00 02 00 00 02 12 00 00
    E0 6E EC 6B C7 2D CC E1
    00 03 AA*4096 00*512
  )");
}

[[nodiscard]] std::vector<std::uint8_t> golden_strata_rle() {
  return golden(R"(
    56 58 43 48 01 00 38 00 01 00 00 00 04 00 00 00
    FB FF FF FF 02 00 00 00 01 00 00 00 10 00 80 00
    10 00 00 00 08 00 00 00 00 02 00 00 08 02 00 00
    0F 59 F4 7F B0 66 75 43
    03 00 00 40 00 00 00 40 00*512
  )");
}

[[nodiscard]] Chunk air_chunk() {
  return Chunk{ws::world::ChunkCoord{0, 0}};
}

[[nodiscard]] Chunk dense_chunk() {
  Chunk chunk{ws::world::ChunkCoord{-1, 2}};
  chunk.generator_version = 2;
  chunk.content_version = 1;
  std::fill(chunk.blocks.begin(), chunk.blocks.end(), Block::stone);
  return chunk;
}

[[nodiscard]] Chunk mixed_chunk() {
  Chunk chunk{ws::world::ChunkCoord{-2, -3}};
  chunk.generator_version = 2;
  chunk.content_version = 1;
  for (std::size_t i = 0; i < chunk.blocks.size(); ++i) {
    chunk.blocks[i] = i % 2u == 0u ? Block::air : Block::stone;
  }
  return chunk;
}

[[nodiscard]] Chunk strata_chunk() {
  Chunk chunk{ws::world::ChunkCoord{4, -5}};
  chunk.generator_version = 2;
  chunk.content_version = 1;
  const std::size_t half = chunk.blocks.size() / 2u;
  std::fill(chunk.blocks.begin(), chunk.blocks.begin() +
            static_cast<std::ptrdiff_t>(half), Block::stone);
  return chunk;
}

// Independent test-side CRC, also pinned against the standard check string.
[[nodiscard]] std::uint32_t crc32(std::span<const std::uint8_t> bytes) {
  std::uint32_t crc = 0xffffffffu;
  for (const std::uint8_t byte : bytes) {
    crc ^= byte;
    for (int bit = 0; bit < 8; ++bit) {
      if ((crc & 1u) != 0u) {
        crc = (crc >> 1u) ^ 0xedb88320u;
      } else {
        crc >>= 1u;
      }
    }
  }
  return crc ^ 0xffffffffu;
}

void write_u16(std::vector<std::uint8_t>& bytes, std::size_t offset,
               std::uint16_t value) {
  bytes[offset] = static_cast<std::uint8_t>(value & 0xffu);
  bytes[offset + 1] = static_cast<std::uint8_t>(value >> 8u);
}

void write_u32(std::vector<std::uint8_t>& bytes, std::size_t offset,
               std::uint32_t value) {
  for (unsigned i = 0; i < 4; ++i) {
    bytes[offset + i] = static_cast<std::uint8_t>(value >> (i * 8u));
  }
}

[[nodiscard]] std::uint32_t read_u32(
    const std::vector<std::uint8_t>& bytes, std::size_t offset) {
  std::uint32_t value = 0;
  for (unsigned i = 0; i < 4; ++i) {
    value |= static_cast<std::uint32_t>(bytes[offset + i]) << (i * 8u);
  }
  return value;
}

void repair_header(std::vector<std::uint8_t>& bytes) {
  write_u32(bytes, 52, crc32(std::span<const std::uint8_t>(bytes.data(), 52)));
}

void repair_payload(std::vector<std::uint8_t>& bytes) {
  const std::uint32_t payload_bytes = read_u32(bytes, 44);
  write_u32(bytes, 48, crc32(std::span<const std::uint8_t>(
      bytes.data() + voxel::persistence::kChunkHeaderBytes, payload_bytes)));
  repair_header(bytes);
}

void check_golden(const std::vector<std::uint8_t>& actual,
                  const std::vector<std::uint8_t>& expected) {
  REQUIRE(actual.size() == expected.size());
  for (std::size_t i = 0; i < actual.size(); ++i) {
    if (actual[i] != expected[i]) {
      CAPTURE(i);
      CAPTURE(actual[i]);
      CAPTURE(expected[i]);
      CHECK(actual[i] == expected[i]);
      return;
    }
  }
}

void check_error(const std::vector<std::uint8_t>& bytes,
                 ChunkCodecError expected) {
  const auto decoded = voxel::persistence::decode_chunk(bytes);
  REQUIRE_FALSE(decoded.has_value());
  CHECK(decoded.error().code == static_cast<std::int32_t>(expected));
  CHECK(std::string_view(decoded.error().category) == "voxel.chunk_codec");
}

void check_content_round_trip(const Chunk& original) {
  const auto encoded = voxel::persistence::encode_chunk(original);
  REQUIRE(encoded.has_value());
  const auto decoded = voxel::persistence::decode_chunk(*encoded);
  REQUIRE(decoded.has_value());
  CHECK(decoded->coord == original.coord);
  CHECK(decoded->generator_version == original.generator_version);
  CHECK(decoded->content_version == original.content_version);
  CHECK(decoded->blocks == original.blocks);
  REQUIRE(decoded->columns.size() == original.columns.size());
  for (std::size_t i = 0; i < original.columns.size(); ++i) {
    CHECK(decoded->columns[i].biome == original.columns[i].biome);
    CHECK(decoded->columns[i].feature_flags == original.columns[i].feature_flags);
  }
}

}  // namespace

TEST_CASE("chunk codec: independent CRC check value") {
  const std::string check = "123456789";
  CHECK(crc32(std::span<const std::uint8_t>(
      reinterpret_cast<const std::uint8_t*>(check.data()), check.size())) ==
      0xcbf43926u);
}

TEST_CASE("chunk codec: text golden bytes pin uniform palette encoding") {
  const auto air = voxel::persistence::encode_chunk(air_chunk());
  const auto dense = voxel::persistence::encode_chunk(dense_chunk());
  REQUIRE(air.has_value());
  REQUIRE(dense.has_value());
  check_golden(*air, golden_air());
  check_golden(*dense, golden_dense());
  CHECK(air->size() == 569u);
  CHECK(dense->size() == 569u);

  const auto decoded_air = voxel::persistence::decode_chunk(golden_air());
  const auto decoded_dense = voxel::persistence::decode_chunk(golden_dense());
  REQUIRE(decoded_air.has_value());
  REQUIRE(decoded_dense.has_value());
  CHECK(decoded_air->blocks == air_chunk().blocks);
  CHECK(decoded_dense->blocks == dense_chunk().blocks);
  CHECK(decoded_dense->coord == ws::world::ChunkCoord{-1, 2});
}

TEST_CASE("chunk codec: text golden bytes pin palette order and bit packing") {
  ChunkEncodeStats stats;
  const auto encoded = voxel::persistence::encode_chunk(mixed_chunk(), &stats);
  REQUIRE(encoded.has_value());
  check_golden(*encoded, golden_mixed());
  CHECK(stats.selected == ChunkEncoding::palette);
  CHECK(stats.palette_candidate_bytes == 4610u);
  CHECK(stats.rle_candidate_bytes == 131584u);
  check_content_round_trip(mixed_chunk());
}

TEST_CASE("chunk codec: RLE is retained only for a measured payload win") {
  ChunkEncodeStats uniform_stats;
  const auto uniform = voxel::persistence::encode_chunk(air_chunk(),
                                                        &uniform_stats);
  REQUIRE(uniform.has_value());
  CHECK(uniform_stats.selected == ChunkEncoding::palette);
  CHECK(uniform_stats.palette_candidate_bytes == 513u);
  CHECK(uniform_stats.rle_candidate_bytes == 516u);

  ChunkEncodeStats strata_stats;
  const auto strata = voxel::persistence::encode_chunk(strata_chunk(),
                                                       &strata_stats);
  REQUIRE(strata.has_value());
  check_golden(*strata, golden_strata_rle());
  CHECK(strata_stats.selected == ChunkEncoding::rle);
  CHECK(strata_stats.palette_candidate_bytes == 4610u);
  CHECK(strata_stats.rle_candidate_bytes == 520u);
  CHECK(strata->size() == 576u);
  check_content_round_trip(strata_chunk());
}

TEST_CASE("chunk codec: every block and biome round trips without owner state") {
  Chunk original{ws::world::ChunkCoord{-7, 9}};
  original.generator_version = 0xfedcba98u;
  original.content_version = 0x81234567u;
  const auto block_count = static_cast<std::size_t>(Block::count_);
  const auto biome_count = static_cast<std::size_t>(Biome::count_);
  REQUIRE(block_count > 8u);  // exercise a non-byte-aligned palette width
  for (std::size_t i = 0; i < original.blocks.size(); ++i) {
    original.blocks[i] = static_cast<Block>(i % block_count);
  }
  for (std::size_t i = 0; i < original.columns.size(); ++i) {
    original.columns[i] = ColumnMetadata{
        static_cast<Biome>(i % biome_count), static_cast<std::uint8_t>(i)};
  }
  original.state.revision = 99;
  original.state.mark_dirty(ws::world::DirtyFlag::kSave);
  original.mesh_dirty_sections = 0;
  original.meshing_sections = 3;

  const auto first = voxel::persistence::encode_chunk(original);
  const auto second = voxel::persistence::encode_chunk(original);
  REQUIRE(first.has_value());
  REQUIRE(second.has_value());
  CHECK(*first == *second);
  const auto decoded = voxel::persistence::decode_chunk(*first);
  REQUIRE(decoded.has_value());
  CHECK(decoded->blocks == original.blocks);
  CHECK(decoded->coord == original.coord);
  CHECK(decoded->generator_version == original.generator_version);
  CHECK(decoded->content_version == original.content_version);
  for (std::size_t i = 0; i < original.columns.size(); ++i) {
    CHECK(decoded->columns[i].biome == original.columns[i].biome);
    CHECK(decoded->columns[i].feature_flags == original.columns[i].feature_flags);
  }
  CHECK(decoded->state.revision == 0u);
  CHECK(decoded->state.dirty == ws::world::DirtyFlag::kNone);
  CHECK(decoded->state.lifecycle == ws::world::ChunkLifecycle::kAbsent);
  CHECK(decoded->mesh_dirty_sections == Chunk::kAllMeshSections);
  CHECK(decoded->meshing_sections == 0u);
}

TEST_CASE("chunk codec: encode rejects malformed in-memory content") {
  Chunk short_chunk{ws::world::ChunkCoord{0, 0}};
  short_chunk.blocks.resize(1);
  CHECK_FALSE(voxel::persistence::encode_chunk(short_chunk).has_value());

  Chunk bad_block{ws::world::ChunkCoord{0, 0}};
  bad_block.blocks[12] = static_cast<Block>(255);
  CHECK_FALSE(voxel::persistence::encode_chunk(bad_block).has_value());

  Chunk bad_biome{ws::world::ChunkCoord{0, 0}};
  bad_biome.columns[3].biome = static_cast<Biome>(255);
  CHECK_FALSE(voxel::persistence::encode_chunk(bad_biome).has_value());
}

TEST_CASE("chunk codec: truncation at every header/payload prefix is rejected") {
  const auto bytes = golden_air();
  for (std::size_t size = 0; size < bytes.size(); ++size) {
    const auto decoded = voxel::persistence::decode_chunk(
        std::span<const std::uint8_t>(bytes.data(), size));
    CHECK_FALSE(decoded.has_value());
  }

  const auto mixed = golden_mixed();
  const std::vector<std::size_t> cuts{
      56u, 57u, 58u, 59u, 100u, 4000u,
      mixed.size() - 513u, mixed.size() - 1u};
  for (const std::size_t size : cuts) {
    const auto decoded = voxel::persistence::decode_chunk(
        std::span<const std::uint8_t>(mixed.data(), size));
    CHECK_FALSE(decoded.has_value());
  }
}

TEST_CASE("chunk codec: header, trailing bytes and checksums are strict") {
  auto bad_magic = golden_air();
  bad_magic[0] = 'X';
  check_error(bad_magic, ChunkCodecError::bad_magic);

  auto newer = golden_air();
  write_u16(newer, 4, 2);
  repair_header(newer);
  check_error(newer, ChunkCodecError::unsupported_version);

  auto bad_header_size = golden_air();
  write_u16(bad_header_size, 6, 55);
  repair_header(bad_header_size);
  check_error(bad_header_size, ChunkCodecError::invalid_header);

  auto bad_dimensions = golden_air();
  write_u16(bad_dimensions, 30, 64);
  repair_header(bad_dimensions);
  check_error(bad_dimensions, ChunkCodecError::invalid_dimensions);

  auto bad_reserved = golden_air();
  bad_reserved[34] = 1;
  repair_header(bad_reserved);
  check_error(bad_reserved, ChunkCodecError::invalid_header);

  auto bad_encoding = golden_air();
  bad_encoding[8] = 2;
  repair_header(bad_encoding);
  check_error(bad_encoding, ChunkCodecError::invalid_header);

  auto excessive_length = golden_air();
  write_u32(excessive_length, 44, 0xffffffffu);
  repair_header(excessive_length);
  check_error(excessive_length, ChunkCodecError::invalid_header);

  auto bad_metadata_length = golden_air();
  write_u32(bad_metadata_length, 40, 0);
  repair_header(bad_metadata_length);
  check_error(bad_metadata_length, ChunkCodecError::invalid_metadata);

  auto trailing = golden_air();
  trailing.push_back(0);
  check_error(trailing, ChunkCodecError::trailing_bytes);

  auto header_corruption = golden_air();
  header_corruption[12] ^= 1u;
  check_error(header_corruption, ChunkCodecError::checksum_mismatch);

  auto payload_corruption = golden_air();
  payload_corruption.back() ^= 1u;
  check_error(payload_corruption, ChunkCodecError::checksum_mismatch);
}

TEST_CASE("chunk codec: malformed palettes and packed indices are rejected") {
  auto duplicate = golden_mixed();
  duplicate[57] = duplicate[56];
  repair_payload(duplicate);
  check_error(duplicate, ChunkCodecError::invalid_palette);

  auto invalid_id = golden_mixed();
  invalid_id[57] = 255;
  repair_payload(invalid_id);
  check_error(invalid_id, ChunkCodecError::invalid_palette);

  auto bad_width = golden_mixed();
  bad_width[9] = 2;
  repair_header(bad_width);
  check_error(bad_width, ChunkCodecError::invalid_palette);

  auto no_palette = golden_mixed();
  write_u16(no_palette, 10, 0);
  repair_header(no_palette);
  check_error(no_palette, ChunkCodecError::invalid_palette);

  auto bad_packed_length = golden_mixed();
  write_u32(bad_packed_length, 36, 4095);
  repair_header(bad_packed_length);
  check_error(bad_packed_length, ChunkCodecError::invalid_block_data);

  Chunk three_blocks{ws::world::ChunkCoord{0, 0}};
  for (std::size_t i = 0; i < three_blocks.blocks.size(); ++i) {
    three_blocks.blocks[i] = i % 3u == 0u
                                 ? Block::air
                                 : (i % 3u == 1u ? Block::stone : Block::dirt);
  }
  ChunkEncodeStats three_stats;
  auto encoded = voxel::persistence::encode_chunk(three_blocks, &three_stats);
  REQUIRE(encoded.has_value());
  REQUIRE(three_stats.selected == ChunkEncoding::palette);
  CAPTURE(three_stats.palette_candidate_bytes);
  CAPTURE(three_stats.rle_candidate_bytes);
  CAPTURE((*encoded)[8]);
  REQUIRE((*encoded)[9] == 2u);
  REQUIRE((*encoded)[10] == 3u);
  // Three palette bytes precede the packed stream. Index 3 is outside 0..2.
  (*encoded)[voxel::persistence::kChunkHeaderBytes + 3u] = 0xfcu;
  repair_payload(*encoded);
  check_error(*encoded, ChunkCodecError::invalid_block_data);
}

TEST_CASE("chunk codec: malformed RLE runs are rejected before adoption") {
  auto zero_length = golden_strata_rle();
  write_u16(zero_length, 58, 0);
  repair_payload(zero_length);
  check_error(zero_length, ChunkCodecError::invalid_block_data);

  auto reserved = golden_strata_rle();
  reserved[57] = 1;
  repair_payload(reserved);
  check_error(reserved, ChunkCodecError::invalid_block_data);

  auto adjacent_duplicate = golden_strata_rle();
  adjacent_duplicate[60] = adjacent_duplicate[56];
  repair_payload(adjacent_duplicate);
  check_error(adjacent_duplicate, ChunkCodecError::invalid_block_data);

  auto invalid_id = golden_strata_rle();
  invalid_id[56] = 255;
  repair_payload(invalid_id);
  check_error(invalid_id, ChunkCodecError::invalid_block_data);

  auto too_short = golden_strata_rle();
  write_u16(too_short, 58, 0x3fffu);
  repair_payload(too_short);
  check_error(too_short, ChunkCodecError::invalid_block_data);

  auto overflow = golden_strata_rle();
  write_u16(overflow, 58, 0xffffu);
  repair_payload(overflow);
  check_error(overflow, ChunkCodecError::invalid_block_data);

  auto unexpected_palette = golden_strata_rle();
  write_u16(unexpected_palette, 10, 1);
  repair_header(unexpected_palette);
  check_error(unexpected_palette, ChunkCodecError::invalid_palette);

  auto bad_run_length = golden_strata_rle();
  write_u32(bad_run_length, 36, 7);
  repair_header(bad_run_length);
  check_error(bad_run_length, ChunkCodecError::invalid_block_data);
}

TEST_CASE("chunk codec: metadata IDs are validated") {
  auto invalid_biome = golden_air();
  // One palette byte precedes metadata; the first metadata byte is the biome.
  invalid_biome[voxel::persistence::kChunkHeaderBytes + 1u] = 255;
  repair_payload(invalid_biome);
  check_error(invalid_biome, ChunkCodecError::invalid_metadata);
}
