#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "persistence/region_store.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace {

using voxel::Biome;
using voxel::Block;
using voxel::Chunk;
using voxel::ColumnMetadata;
using voxel::persistence::RegionError;
using voxel::persistence::RegionStore;
using voxel::persistence::kChunksPerRegion;
using voxel::persistence::kRegionDataOffset;
using voxel::persistence::kRegionEntryBytes;
using voxel::persistence::kRegionHeaderBytes;
using voxel::persistence::region_filename;
using voxel::persistence::region_location;

class FakeFileSystem final : public ws::settings::FileSystem {
public:
  std::map<std::string, std::string, std::less<>> files;
  bool fail_read = false;
  bool fail_write = false;
  bool fail_rename = false;
  bool fail_remove = false;
  std::size_t read_limit = std::numeric_limits<std::size_t>::max();
  std::size_t write_limit = std::numeric_limits<std::size_t>::max();
  int write_calls = 0;
  int rename_calls = 0;

  [[nodiscard]] ws::core::Result<std::string> read(
      std::string_view path) const override {
    if (fail_read) return ws::core::fail(1, "fake.fs", "injected read failure");
    const auto it = files.find(path);
    if (it == files.end()) return ws::core::fail(1, "fake.fs", "missing file");
    return it->second.substr(0, std::min(read_limit, it->second.size()));
  }

  ws::core::Status write(std::string_view path,
                         std::string_view bytes) override {
    ++write_calls;
    if (fail_write) return ws::core::fail(1, "fake.fs", "injected write failure");
    const std::string temp = std::string{path} + ".tmp";
    files[temp] = std::string{bytes.substr(0, std::min(write_limit, bytes.size()))};
    if (write_limit < bytes.size()) {
      return ws::core::fail(1, "fake.fs", "injected short write");
    }
    return rename(temp, path);
  }

  ws::core::Status rename(std::string_view from,
                          std::string_view to) override {
    ++rename_calls;
    if (fail_rename) return ws::core::fail(1, "fake.fs", "injected rename failure");
    const auto it = files.find(from);
    if (it == files.end()) return ws::core::fail(1, "fake.fs", "missing rename source");
    std::string bytes = std::move(it->second);
    files.erase(it);
    files.insert_or_assign(std::string{to}, std::move(bytes));
    return {};
  }

  bool remove(std::string_view path) override {
    if (fail_remove) return false;
    files.erase(std::string{path});
    return true;
  }

  [[nodiscard]] bool exists(std::string_view path) const override {
    return files.contains(path);
  }
};

[[nodiscard]] Chunk uniform_chunk(ws::world::ChunkCoord coord, Block block) {
  Chunk chunk{coord};
  chunk.generator_version = 2;
  chunk.content_version = 1;
  std::fill(chunk.blocks.begin(), chunk.blocks.end(), block);
  return chunk;
}

[[nodiscard]] Chunk mixed_chunk(ws::world::ChunkCoord coord) {
  Chunk chunk{coord};
  chunk.generator_version = 2;
  chunk.content_version = 1;
  for (std::size_t i = 0; i < chunk.blocks.size(); ++i) {
    chunk.blocks[i] = i % 2u == 0u ? Block::air : Block::stone;
  }
  for (std::size_t i = 0; i < chunk.columns.size(); ++i) {
    chunk.columns[i] = ColumnMetadata{
        static_cast<Biome>(i % static_cast<std::size_t>(Biome::count_)),
        static_cast<std::uint8_t>(i)};
  }
  return chunk;
}

void check_content(const Chunk& actual, const Chunk& expected) {
  CHECK(actual.coord == expected.coord);
  CHECK(actual.generator_version == expected.generator_version);
  CHECK(actual.content_version == expected.content_version);
  CHECK(actual.blocks == expected.blocks);
  REQUIRE(actual.columns.size() == expected.columns.size());
  for (std::size_t i = 0; i < actual.columns.size(); ++i) {
    CHECK(actual.columns[i].biome == expected.columns[i].biome);
    CHECK(actual.columns[i].feature_flags == expected.columns[i].feature_flags);
  }
}

void check_error(const ws::core::Result<Chunk>& result, RegionError expected) {
  REQUIRE_FALSE(result.has_value());
  CHECK(result.error().code == static_cast<std::int32_t>(expected));
  CHECK(std::string_view{result.error().category} == "voxel.region");
}

void check_error(const ws::core::Status& status, RegionError expected) {
  REQUIRE_FALSE(status.has_value());
  CHECK(status.error().code == static_cast<std::int32_t>(expected));
  CHECK(std::string_view{status.error().category} == "voxel.region");
}

[[nodiscard]] std::span<const std::uint8_t> as_bytes(std::string_view bytes) {
  return std::span<const std::uint8_t>{
      reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size()};
}

[[nodiscard]] std::uint32_t read_u32(std::string_view bytes, std::size_t offset) {
  const auto raw = as_bytes(bytes);
  return static_cast<std::uint32_t>(raw[offset]) |
         (static_cast<std::uint32_t>(raw[offset + 1]) << 8u) |
         (static_cast<std::uint32_t>(raw[offset + 2]) << 16u) |
         (static_cast<std::uint32_t>(raw[offset + 3]) << 24u);
}

void write_u16(std::string& bytes, std::size_t offset, std::uint16_t value) {
  bytes[offset] = static_cast<char>(value & 0xffu);
  bytes[offset + 1] = static_cast<char>(value >> 8u);
}

void write_u32(std::string& bytes, std::size_t offset, std::uint32_t value) {
  for (unsigned i = 0; i < 4; ++i) {
    bytes[offset + i] = static_cast<char>(value >> (i * 8u));
  }
}

[[nodiscard]] std::uint32_t crc32(std::span<const std::uint8_t> bytes) {
  std::uint32_t crc = 0xffffffffu;
  for (const std::uint8_t byte : bytes) {
    crc ^= byte;
    for (int bit = 0; bit < 8; ++bit) {
      crc = (crc & 1u) != 0u ? (crc >> 1u) ^ 0xedb88320u : crc >> 1u;
    }
  }
  return crc ^ 0xffffffffu;
}

void repair_directory(std::string& bytes) {
  REQUIRE(bytes.size() >= kRegionDataOffset);
  write_u32(bytes, 28, 0);
  write_u32(bytes, 28,
            crc32(as_bytes(bytes).subspan(0, kRegionDataOffset)));
}

[[nodiscard]] std::size_t entry_offset(std::size_t slot) {
  return kRegionHeaderBytes + slot * kRegionEntryBytes;
}

[[nodiscard]] std::string record_at(std::string_view region, std::size_t slot) {
  const auto offset = read_u32(region, entry_offset(slot));
  const auto length = read_u32(region, entry_offset(slot) + 4);
  REQUIRE(offset != 0u);
  REQUIRE(offset + length <= region.size());
  return std::string{region.substr(offset, length)};
}

void replace_record(std::string& region, std::size_t slot,
                    std::string_view record) {
  const auto offset = read_u32(region, entry_offset(slot));
  const auto length = read_u32(region, entry_offset(slot) + 4);
  REQUIRE(length == record.size());
  region.replace(offset, length, record);
}

[[nodiscard]] std::string two_chunk_region(FakeFileSystem& files,
                                           RegionStore& store) {
  REQUIRE(store.save_chunk(uniform_chunk({0, 0}, Block::air)));
  REQUIRE(store.save_chunk(uniform_chunk({1, 0}, Block::stone)));
  return files.files.at("world/r.0.0.vxr");
}

}  // namespace

TEST_CASE("region store: negative coordinates use floor division and stable slots") {
  const auto negative = region_location({-1, -1});
  CHECK(negative.region == ws::world::ChunkCoord{-1, -1});
  CHECK(negative.local_x == 31u);
  CHECK(negative.local_z == 31u);
  CHECK(negative.slot == 1023u);

  const auto negative_edge = region_location({-32, -32});
  CHECK(negative_edge.region == ws::world::ChunkCoord{-1, -1});
  CHECK(negative_edge.slot == 0u);

  const auto next_negative = region_location({-33, -33});
  CHECK(next_negative.region == ws::world::ChunkCoord{-2, -2});
  CHECK(next_negative.slot == 1023u);
  CHECK(region_location({-64, -64}).slot == 0u);

  CHECK(region_location({31, 31}).region == ws::world::ChunkCoord{0, 0});
  CHECK(region_location({31, 31}).slot == 1023u);
  CHECK(region_location({32, 32}).region == ws::world::ChunkCoord{1, 1});
  CHECK(region_location({32, 32}).slot == 0u);
  CHECK(region_filename({-2, 3}) == "r.-2.3.vxr");
  CHECK(crc32(as_bytes("123456789")) == 0xcbf43926u);
}

TEST_CASE("region store: sparse regions round-trip complete VXCH chunks") {
  FakeFileSystem files;
  RegionStore store{files, "world/"};
  const auto air = uniform_chunk({0, 0}, Block::air);
  const auto dense = uniform_chunk({31, 31}, Block::stone);
  const auto negative = mixed_chunk({-1, -1});
  REQUIRE(store.save_chunk(air));
  REQUIRE(store.save_chunk(dense));
  REQUIRE(store.save_chunk(negative));
  CHECK(files.files.size() == 2u);

  const auto& region = files.files.at("world/r.0.0.vxr");
  CHECK(region.size() == kRegionDataOffset + 569u + 569u);
  CHECK(read_u32(region, entry_offset(0)) == kRegionDataOffset);
  CHECK(read_u32(region, entry_offset(0) + 4) == 569u);
  CHECK(read_u32(region, entry_offset(1)) == 0u);
  CHECK(read_u32(region, entry_offset(1023)) == kRegionDataOffset + 569u);
  CHECK(read_u32(region, entry_offset(1023) + 4) == 569u);

  const auto loaded_air = store.load_chunk({0, 0});
  const auto loaded_dense = store.load_chunk({31, 31});
  const auto loaded_negative = store.load_chunk({-1, -1});
  REQUIRE(loaded_air.has_value());
  REQUIRE(loaded_dense.has_value());
  REQUIRE(loaded_negative.has_value());
  check_content(*loaded_air, air);
  check_content(*loaded_dense, dense);
  check_content(*loaded_negative, negative);
  check_error(store.load_chunk({1, 0}), RegionError::not_found);

  REQUIRE(store.save_chunk(air));
  CHECK(files.files.at("world/r.0.0.vxr") == region);
}

TEST_CASE("region store: replacing one slot preserves every other record") {
  FakeFileSystem files;
  RegionStore store{files, "world"};
  REQUIRE(store.save_chunk(uniform_chunk({0, 0}, Block::air)));
  REQUIRE(store.save_chunk(uniform_chunk({1, 0}, Block::stone)));
  const auto before = files.files.at("world/r.0.0.vxr");
  const auto untouched = record_at(before, 1);

  const auto replacement = mixed_chunk({0, 0});
  REQUIRE(store.save_chunk(replacement));
  const auto& after = files.files.at("world/r.0.0.vxr");
  CHECK(record_at(after, 1) == untouched);
  CHECK(read_u32(after, entry_offset(1)) ==
        read_u32(after, entry_offset(0)) + read_u32(after, entry_offset(0) + 4));
  const auto loaded = store.load_chunk({0, 0});
  REQUIRE(loaded.has_value());
  check_content(*loaded, replacement);
}

TEST_CASE("region store: stale temporary files are removed before one atomic write") {
  FakeFileSystem files;
  RegionStore store{files, "world"};
  REQUIRE(store.save_chunk(uniform_chunk({0, 0}, Block::air)));
  const auto old_region = files.files.at("world/r.0.0.vxr");
  const std::string temp = "world/r.0.0.vxr.tmp";
  files.files[temp] = "stale temporary bytes";

  REQUIRE(store.save_chunk(uniform_chunk({0, 0}, Block::stone)));
  CHECK_FALSE(files.exists(temp));
  CHECK(files.files.at("world/r.0.0.vxr") != old_region);
  CHECK(files.rename_calls == 2);

  const auto valid_region = files.files.at("world/r.0.0.vxr");
  const int writes_before = files.write_calls;
  files.files[temp] = "undeletable stale bytes";
  files.fail_remove = true;
  check_error(store.save_chunk(uniform_chunk({0, 0}, Block::air)),
              RegionError::temp_cleanup_failed);
  CHECK(files.files.at("world/r.0.0.vxr") == valid_region);
  CHECK(files.write_calls == writes_before);
}

TEST_CASE("region store: short writes and failed rename preserve the old region") {
  FakeFileSystem files;
  RegionStore store{files, "world"};
  REQUIRE(store.save_chunk(uniform_chunk({0, 0}, Block::air)));
  const auto old_region = files.files.at("world/r.0.0.vxr");
  const std::string temp = "world/r.0.0.vxr.tmp";

  files.write_limit = 19;
  check_error(store.save_chunk(uniform_chunk({0, 0}, Block::stone)), RegionError::io);
  CHECK(files.files.at("world/r.0.0.vxr") == old_region);
  CHECK_FALSE(files.exists(temp));

  files.write_limit = std::numeric_limits<std::size_t>::max();
  files.fail_rename = true;
  check_error(store.save_chunk(uniform_chunk({0, 0}, Block::stone)), RegionError::io);
  CHECK(files.files.at("world/r.0.0.vxr") == old_region);
  CHECK_FALSE(files.exists(temp));

  files.fail_rename = false;
  files.fail_write = true;
  check_error(store.save_chunk(uniform_chunk({0, 0}, Block::stone)), RegionError::io);
  CHECK(files.files.at("world/r.0.0.vxr") == old_region);
  const auto loaded = store.load_chunk({0, 0});
  REQUIRE(loaded.has_value());
  CHECK(loaded->blocks[0] == Block::air);
}

TEST_CASE("region store: read failures and short reads never replace valid data") {
  FakeFileSystem files;
  RegionStore store{files, "world"};
  const auto old_region = two_chunk_region(files, store);

  files.fail_read = true;
  check_error(store.load_chunk({0, 0}), RegionError::io);
  check_error(store.save_chunk(uniform_chunk({2, 0}, Block::dirt)), RegionError::io);
  CHECK(files.files.at("world/r.0.0.vxr") == old_region);
  files.fail_read = false;

  const std::vector<std::size_t> cuts{
      0u, 1u, 3u, 4u, 31u, 32u, 33u, kRegionDataOffset - 1u,
      kRegionDataOffset, kRegionDataOffset + 55u, old_region.size() - 1u};
  for (const std::size_t cut : cuts) {
    CAPTURE(cut);
    files.read_limit = cut;
    check_error(store.load_chunk({0, 0}), RegionError::truncated);
    check_error(store.save_chunk(uniform_chunk({2, 0}, Block::dirt)),
                RegionError::truncated);
    CHECK(files.files.at("world/r.0.0.vxr") == old_region);
  }
}

TEST_CASE("region store: trailing bytes are rejected and never overwritten") {
  FakeFileSystem files;
  RegionStore store{files, "world"};
  auto region = two_chunk_region(files, store);
  region.push_back('\0');
  files.files["world/r.0.0.vxr"] = region;
  check_error(store.load_chunk({0, 0}), RegionError::trailing_bytes);
  check_error(store.save_chunk(uniform_chunk({2, 0}, Block::dirt)),
              RegionError::trailing_bytes);
  CHECK(files.files.at("world/r.0.0.vxr") == region);
}

TEST_CASE("region store: header identity, versions and checksum are strict") {
  FakeFileSystem files;
  RegionStore store{files, "world"};
  const auto valid = two_chunk_region(files, store);
  const std::string path = "world/r.0.0.vxr";

  auto bad = valid;
  bad[0] = 'X';
  files.files[path] = bad;
  check_error(store.load_chunk({0, 0}), RegionError::bad_magic);

  bad = valid;
  write_u16(bad, 4, 2);
  files.files[path] = bad;
  check_error(store.load_chunk({0, 0}), RegionError::unsupported_version);

  bad = valid;
  write_u16(bad, 6, 31);
  files.files[path] = bad;
  check_error(store.load_chunk({0, 0}), RegionError::invalid_header);

  bad = valid;
  write_u16(bad, 8, 16);
  files.files[path] = bad;
  check_error(store.load_chunk({0, 0}), RegionError::invalid_dimensions);

  bad = valid;
  write_u32(bad, 12, 1);
  files.files[path] = bad;
  check_error(store.load_chunk({0, 0}), RegionError::invalid_header);

  bad = valid;
  write_u16(bad, 20, 1023);
  files.files[path] = bad;
  check_error(store.load_chunk({0, 0}), RegionError::invalid_header);

  bad = valid;
  write_u32(bad, 24, 0xffffffffu);
  files.files[path] = bad;
  check_error(store.load_chunk({0, 0}), RegionError::invalid_header);

  bad = valid;
  bad[entry_offset(0)] ^= 1;
  files.files[path] = bad;
  check_error(store.load_chunk({0, 0}), RegionError::invalid_directory);
  CHECK(files.files.at(path) != valid);
}

TEST_CASE("region store: malformed directory entries cannot redirect records") {
  FakeFileSystem files;
  RegionStore store{files, "world"};
  const auto valid = two_chunk_region(files, store);
  const std::string path = "world/r.0.0.vxr";
  auto bad = valid;

  bad[entry_offset(0) + 8] = 1;
  repair_directory(bad);
  files.files[path] = bad;
  check_error(store.load_chunk({0, 0}), RegionError::invalid_directory);

  bad = valid;
  write_u32(bad, entry_offset(0), 0);
  repair_directory(bad);
  files.files[path] = bad;
  check_error(store.load_chunk({0, 0}), RegionError::invalid_directory);

  bad = valid;
  write_u32(bad, entry_offset(0) + 4, 55);
  repair_directory(bad);
  files.files[path] = bad;
  check_error(store.load_chunk({0, 0}), RegionError::invalid_directory);

  bad = valid;
  write_u32(bad, entry_offset(0), kRegionDataOffset + 1u);
  repair_directory(bad);
  files.files[path] = bad;
  check_error(store.load_chunk({0, 0}), RegionError::invalid_directory);

  bad = valid;
  write_u32(bad, entry_offset(1), kRegionDataOffset);
  repair_directory(bad);
  files.files[path] = bad;
  check_error(store.load_chunk({0, 0}), RegionError::invalid_directory);

  bad = valid;
  write_u32(bad, entry_offset(1) + 4, 568);
  repair_directory(bad);
  files.files[path] = bad;
  check_error(store.load_chunk({0, 0}), RegionError::invalid_directory);
}

TEST_CASE("region store: embedded coordinates and corruption refuse destructive saves") {
  FakeFileSystem files;
  RegionStore store{files, "world"};
  const auto valid = two_chunk_region(files, store);
  const std::string path = "world/r.0.0.vxr";

  auto wrong_coord = voxel::persistence::encode_chunk(
      uniform_chunk({2, 2}, Block::air));
  REQUIRE(wrong_coord.has_value());
  REQUIRE(wrong_coord->size() == 569u);
  auto bad = valid;
  replace_record(bad, 0, std::string_view{
      reinterpret_cast<const char*>(wrong_coord->data()), wrong_coord->size()});
  files.files[path] = bad;
  check_error(store.load_chunk({0, 0}), RegionError::invalid_chunk);
  check_error(store.save_chunk(uniform_chunk({0, 0}, Block::air)),
              RegionError::invalid_chunk);
  CHECK(files.files.at(path) == bad);

  bad = valid;
  bad[kRegionDataOffset + 56] ^= 1;
  files.files[path] = bad;
  check_error(store.load_chunk({0, 0}), RegionError::invalid_chunk);
  const auto healthy = store.load_chunk({1, 0});
  REQUIRE(healthy.has_value());
  CHECK(healthy->blocks[0] == Block::stone);
  check_error(store.save_chunk(uniform_chunk({2, 0}, Block::dirt)),
              RegionError::invalid_chunk);
  CHECK(files.files.at(path) == bad);
}

TEST_CASE("region store: absent files and malformed in-memory chunks are explicit") {
  FakeFileSystem files;
  RegionStore store{files, "world"};
  check_error(store.load_chunk({0, 0}), RegionError::not_found);
  CHECK(files.write_calls == 0);

  Chunk invalid = uniform_chunk({0, 0}, Block::air);
  invalid.blocks.resize(1);
  check_error(store.save_chunk(invalid), RegionError::invalid_chunk);
  CHECK(files.files.empty());
  CHECK(files.write_calls == 0);
}
