#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "chunk_streamer.hpp"
#include "persistence/chunk_saver.hpp"
#include "persistence/world_manifest.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace {

using voxel::Block;
using voxel::Chunk;
using voxel::ChunkLoad;
using voxel::ChunkOrigin;
using voxel::World;
using voxel::persistence::ChunkSaveService;
using voxel::persistence::RegionError;
using voxel::persistence::RegionStore;
using voxel::persistence::SavedChunkSource;
using voxel::persistence::WorldIdentity;
using voxel::persistence::kChunksPerRegion;
using voxel::persistence::kMaxRegionFileBytes;
using voxel::persistence::kRegionDataOffset;
using voxel::persistence::kRegionEntryBytes;
using voxel::persistence::kRegionHeaderBytes;
using voxel::persistence::region_location;
using ws::world::ChunkCoord;

constexpr WorldIdentity kIdentity{42, 2, 1};
const std::string kRoot = "world/regions";
const std::string kPath = kRoot + "/r.0.0.vxr";

class FakeFileSystem final : public ws::settings::FileSystem {
 public:
  std::map<std::string, std::string, std::less<>> files;
  std::vector<std::string> events;
  bool fail_read = false;
  std::string fail_write_contains;
  int write_failures = 0;
  bool fail_quarantine = false;
  bool fail_activation = false;
  bool fail_rollback = false;
  std::string fail_remove_contains;
  int remove_failures = 0;
  bool synchronize_two_reads = false;
  std::string synchronized_path = kPath;
  std::thread::id recovery_thread{};

  [[nodiscard]] ws::core::Result<std::string> read(
      std::string_view path) const override {
    std::string bytes;
    {
      std::scoped_lock lock{mutex_};
      if (fail_read) return ws::core::fail(1, "fake.fs", "injected read failure");
      const auto it = files.find(path);
      if (it == files.end()) return ws::core::fail(1, "fake.fs", "missing file");
      bytes = it->second;
    }
    if (synchronize_two_reads && path == synchronized_path) {
      const int ticket = ++region_reads_;
      if (ticket <= 2) {
        while (region_reads_.load() < 2) std::this_thread::yield();
      }
    }
    return bytes;
  }

  ws::core::Status write(std::string_view path,
                         std::string_view bytes) override {
    std::scoped_lock lock{mutex_};
    events.push_back("write:" + std::string{path});
    if (path.find(".recover") != std::string_view::npos) {
      recovery_thread = std::this_thread::get_id();
    }
    if (write_failures > 0 &&
        path.find(fail_write_contains) != std::string_view::npos) {
      --write_failures;
      return ws::core::fail(1, "fake.fs", "injected write failure");
    }
    // Inline the atomic temp+rename operation to avoid recursively taking the
    // fake's lock. One disk worker still owns each path, as in StdFileSystem.
    const std::string temporary = std::string{path} + ".tmp";
    files[temporary] = std::string{bytes};
    auto it = files.find(temporary);
    std::string moved = std::move(it->second);
    files.erase(it);
    files.insert_or_assign(std::string{path}, std::move(moved));
    return {};
  }

  ws::core::Status rename(std::string_view from,
                          std::string_view to) override {
    std::scoped_lock lock{mutex_};
    events.push_back("rename:" + std::string{from} + "->" + std::string{to});
    const bool quarantine = to.find(".corrupt") != std::string_view::npos;
    const bool activation = from.find(".recover") != std::string_view::npos &&
                            to.ends_with(".vxr");
    const bool rollback = from.find(".corrupt") != std::string_view::npos &&
                          to.ends_with(".vxr");
    if ((quarantine && fail_quarantine) || (activation && fail_activation) ||
        (rollback && fail_rollback)) {
      return ws::core::fail(1, "fake.fs", "injected rename failure");
    }
    const auto it = files.find(from);
    if (it == files.end()) return ws::core::fail(1, "fake.fs", "missing rename");
    std::string bytes = std::move(it->second);
    files.erase(it);
    files.insert_or_assign(std::string{to}, std::move(bytes));
    return {};
  }

  bool remove(std::string_view path) override {
    std::scoped_lock lock{mutex_};
    events.push_back("remove:" + std::string{path});
    if (remove_failures > 0 &&
        path.find(fail_remove_contains) != std::string_view::npos) {
      --remove_failures;
      return false;
    }
    files.erase(std::string{path});
    return true;
  }

  [[nodiscard]] bool exists(std::string_view path) const override {
    std::scoped_lock lock{mutex_};
    return files.contains(path);
  }

 private:
  mutable std::mutex mutex_;
  mutable std::atomic<int> region_reads_{0};
};

[[nodiscard]] Chunk generated_chunk(ChunkCoord coord,
                                    Block block = Block::stone) {
  Chunk chunk{coord};
  chunk.generator_version = kIdentity.generator_version;
  chunk.content_version = kIdentity.content_version;
  std::fill(chunk.blocks.begin(), chunk.blocks.end(), block);
  chunk.state.lifecycle = ws::world::ChunkLifecycle::kGenerating;
  return chunk;
}

[[nodiscard]] std::span<const std::uint8_t> as_bytes(std::string_view bytes) {
  return std::span<const std::uint8_t>{
      reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size()};
}

[[nodiscard]] std::uint32_t read_u32(std::string_view bytes,
                                     std::size_t offset) {
  const auto raw = as_bytes(bytes);
  return static_cast<std::uint32_t>(raw[offset]) |
         (static_cast<std::uint32_t>(raw[offset + 1]) << 8u) |
         (static_cast<std::uint32_t>(raw[offset + 2]) << 16u) |
         (static_cast<std::uint32_t>(raw[offset + 3]) << 24u);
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

[[nodiscard]] std::size_t entry_offset(ChunkCoord coord) {
  return kRegionHeaderBytes +
         static_cast<std::size_t>(region_location(coord).slot) *
             kRegionEntryBytes;
}

void corrupt_record(std::string& region, ChunkCoord coord) {
  const std::size_t directory = entry_offset(coord);
  const std::size_t offset = read_u32(region, directory);
  const std::size_t length = read_u32(region, directory + 4);
  REQUIRE(offset >= kRegionDataOffset);
  REQUIRE(length > 0);
  REQUIRE(offset + length <= region.size());
  region[offset + length - 1] =
      static_cast<char>(region[offset + length - 1] ^ 0x5a);
}

void seed_three_chunks(FakeFileSystem& files) {
  RegionStore regions{files, kRoot};
  REQUIRE(regions.save_chunk(generated_chunk({0, 0}, Block::bricks)));
  REQUIRE(regions.save_chunk(generated_chunk({1, 0}, Block::stone)));
  REQUIRE(regions.save_chunk(generated_chunk({2, 0}, Block::glass)));
}

class DirectRecoverySource {
 public:
  explicit DirectRecoverySource(FakeFileSystem& files) {
    source = std::make_unique<SavedChunkSource>(
        files, kRoot, kIdentity,
        [this](const Chunk& replacement,
               const ws::core::Error&) -> ws::core::Result<Chunk> {
          ++recoveries;
          auto recovered = source->recover_snapshot(replacement);
          if (!recovered) {
            return ws::core::unexpected<ws::core::Error>(recovered.error());
          }
          return source->load_saved(replacement.coord);
        });
  }

  [[nodiscard]] ws::core::Result<ChunkLoad> load(
      ChunkCoord coord, Block block = Block::stone) {
    return source->load_or_generate(
        coord, {},
        [this, block](ChunkCoord requested,
                      const ws::jobs::CancelToken&) -> ws::core::Result<Chunk> {
          ++generations;
          return generated_chunk(requested, block);
        });
  }

  std::unique_ptr<SavedChunkSource> source;
  int generations = 0;
  int recoveries = 0;
};

TEST_CASE("recovery: healthy records survive and each original is quarantined") {
  FakeFileSystem files;
  seed_three_chunks(files);
  corrupt_record(files.files[kPath], {0, 0});
  corrupt_record(files.files[kPath], {2, 0});
  const std::string original = files.files.at(kPath);
  RegionStore regions{files, kRoot};

  auto first = regions.recover_chunk(generated_chunk({0, 0}, Block::bricks));
  REQUIRE(first.has_value());
  CHECK(first->replaced);
  CHECK(first->preserved_chunks == 1);
  CHECK(first->quarantine_path == kPath + ".corrupt");
  CHECK(files.files.at(first->quarantine_path) == original);
  CHECK(files.files.at(kPath) != original);

  const auto target = regions.load_chunk({0, 0});
  const auto& rebuilt = files.files.at(kPath);
  const std::size_t healthy_offset = read_u32(rebuilt, entry_offset({1, 0}));
  CHECK(read_u32(rebuilt, healthy_offset) == 0x48435856u);
  const auto healthy = regions.load_chunk({1, 0});
  const auto other_damage = regions.load_chunk({2, 0});
  REQUIRE(target.has_value());
  if (!healthy) FAIL(healthy.error().message);
  REQUIRE(healthy.has_value());
  CHECK(target->blocks == generated_chunk({0, 0}, Block::bricks).blocks);
  CHECK(healthy->blocks == generated_chunk({1, 0}, Block::stone).blocks);
  REQUIRE_FALSE(other_damage.has_value());
  CHECK(other_damage.error().code ==
        static_cast<std::int32_t>(RegionError::not_found));

  auto second = regions.recover_chunk(generated_chunk({2, 0}, Block::glass));
  REQUIRE(second.has_value());
  CHECK(second->preserved_chunks == 2);
  CHECK(second->quarantine_path == kPath + ".corrupt.1");
  CHECK(files.files.at(kPath + ".corrupt") == original);
  REQUIRE(regions.load_chunk({0, 0}).has_value());
  REQUIRE(regions.load_chunk({1, 0}).has_value());
  REQUIRE(regions.load_chunk({2, 0}).has_value());
}

TEST_CASE("recovery: opt-in source regenerates incompatible versions only") {
  SUBCASE("generator version") {
    FakeFileSystem files;
    RegionStore regions{files, kRoot};
    Chunk old = generated_chunk({0, 0}, Block::bricks);
    old.generator_version = 1;
    REQUIRE(regions.save_chunk(old));
    const std::string original = files.files.at(kPath);
    SavedChunkSource strict{files, kRoot, kIdentity};
    int strict_generations = 0;
    const auto rejected = strict.load_or_generate(
        {0, 0}, {},
        [&](ChunkCoord coord, const ws::jobs::CancelToken&)
            -> ws::core::Result<Chunk> {
          ++strict_generations;
          return generated_chunk(coord);
        });
    REQUIRE_FALSE(rejected.has_value());
    CHECK(strict_generations == 0);
    CHECK(files.files.at(kPath) == original);

    DirectRecoverySource recovering{files};
    const auto recovered = recovering.load({0, 0});
    REQUIRE(recovered.has_value());
    CHECK(recovered->origin == ChunkOrigin::generated);
    CHECK(recovered->chunk.generator_version == 2);
    CHECK(recovering.generations == 1);
    CHECK(recovering.recoveries == 1);
    CHECK(files.files.at(kPath + ".corrupt") == original);

    // A compatible target installed before the disk job wins without another
    // quarantine or replacement, even if this replacement differs.
    auto racing = recovering.source->recover_snapshot(
        generated_chunk({0, 0}, Block::glass));
    REQUIRE(racing.has_value());
    CHECK_FALSE(racing->replaced);
    CHECK_FALSE(files.files.contains(kPath + ".corrupt.1"));
    const auto durable = recovering.source->load_saved({0, 0});
    REQUIRE(durable.has_value());
    CHECK(durable->blocks == generated_chunk({0, 0}).blocks);
  }
  SUBCASE("content version") {
    FakeFileSystem files;
    RegionStore regions{files, kRoot};
    Chunk old = generated_chunk({0, 0}, Block::bricks);
    old.content_version = 99;
    REQUIRE(regions.save_chunk(old));
    DirectRecoverySource recovering{files};
    const auto recovered = recovering.load({0, 0});
    REQUIRE(recovered.has_value());
    CHECK(recovered->chunk.content_version == 1);
    CHECK(files.files.contains(kPath + ".corrupt"));
  }
  SUBCASE("unknown region version") {
    FakeFileSystem files;
    RegionStore regions{files, kRoot};
    REQUIRE(regions.save_chunk(generated_chunk({0, 0})));
    files.files[kPath][4] = static_cast<char>(99);
    const std::string original = files.files.at(kPath);
    DirectRecoverySource recovering{files};
    const auto recovered = recovering.load({0, 0});
    REQUIRE(recovered.has_value());
    CHECK(recovering.generations == 1);
    CHECK(files.files.at(kPath + ".corrupt") == original);
  }
}

TEST_CASE("recovery: I/O and invalid replacements never heal or overwrite") {
  FakeFileSystem files;
  seed_three_chunks(files);
  corrupt_record(files.files[kPath], {0, 0});
  const std::string original = files.files.at(kPath);
  DirectRecoverySource recovering{files};

  files.fail_read = true;
  const auto io = recovering.load({0, 0});
  REQUIRE_FALSE(io.has_value());
  CHECK(io.error().code == static_cast<std::int32_t>(RegionError::io));
  CHECK(recovering.generations == 0);
  CHECK(recovering.recoveries == 0);
  CHECK(files.files.at(kPath) == original);
  CHECK_FALSE(files.files.contains(kPath + ".corrupt"));

  files.fail_read = false;
  const auto invalid = recovering.source->load_or_generate(
      {0, 0}, {},
      [](ChunkCoord coord, const ws::jobs::CancelToken&)
          -> ws::core::Result<Chunk> {
        Chunk replacement = generated_chunk(coord);
        replacement.generator_version = 999;
        return replacement;
      });
  REQUIRE_FALSE(invalid.has_value());
  CHECK(files.files.at(kPath) == original);
  CHECK_FALSE(files.files.contains(kPath + ".corrupt"));
}

TEST_CASE("recovery: staging, rename and rollback failures preserve evidence") {
  SUBCASE("staging write fails before touching the active file") {
    FakeFileSystem files;
    seed_three_chunks(files);
    corrupt_record(files.files[kPath], {0, 0});
    const std::string original = files.files.at(kPath);
    files.fail_write_contains = ".recover";
    files.write_failures = 1;
    RegionStore regions{files, kRoot};
    const auto failed = regions.recover_chunk(generated_chunk({0, 0}));
    REQUIRE_FALSE(failed.has_value());
    CHECK(failed.error().code == static_cast<std::int32_t>(RegionError::io));
    CHECK(files.files.at(kPath) == original);
    CHECK_FALSE(files.files.contains(kPath + ".corrupt"));
  }
  SUBCASE("stale staging cleanup fails before touching the active file") {
    FakeFileSystem files;
    seed_three_chunks(files);
    corrupt_record(files.files[kPath], {0, 0});
    const std::string original = files.files.at(kPath);
    files.files[kPath + ".recover"] = "stale";
    files.fail_remove_contains = ".recover";
    files.remove_failures = 1;
    RegionStore regions{files, kRoot};
    const auto failed = regions.recover_chunk(generated_chunk({0, 0}));
    REQUIRE_FALSE(failed.has_value());
    CHECK(failed.error().code ==
          static_cast<std::int32_t>(RegionError::temp_cleanup_failed));
    CHECK(files.files.at(kPath) == original);
    CHECK_FALSE(files.files.contains(kPath + ".corrupt"));
  }
  SUBCASE("quarantine refusal leaves the original active") {
    FakeFileSystem files;
    seed_three_chunks(files);
    corrupt_record(files.files[kPath], {0, 0});
    const std::string original = files.files.at(kPath);
    files.fail_quarantine = true;
    RegionStore regions{files, kRoot};
    const auto failed = regions.recover_chunk(generated_chunk({0, 0}));
    REQUIRE_FALSE(failed.has_value());
    CHECK(failed.error().code ==
          static_cast<std::int32_t>(RegionError::quarantine_failed));
    CHECK(files.files.at(kPath) == original);
    CHECK_FALSE(files.files.contains(kPath + ".corrupt"));
    CHECK_FALSE(files.files.contains(kPath + ".recover"));
  }
  SUBCASE("activation failure restores the original") {
    FakeFileSystem files;
    seed_three_chunks(files);
    corrupt_record(files.files[kPath], {0, 0});
    const std::string original = files.files.at(kPath);
    files.fail_activation = true;
    RegionStore regions{files, kRoot};
    const auto failed = regions.recover_chunk(generated_chunk({0, 0}));
    REQUIRE_FALSE(failed.has_value());
    CHECK(failed.error().code ==
          static_cast<std::int32_t>(RegionError::recovery_activate_failed));
    CHECK(failed.error().message.find("restored") != std::string::npos);
    CHECK(files.files.at(kPath) == original);
    CHECK_FALSE(files.files.contains(kPath + ".corrupt"));
  }
  SUBCASE("failed rollback leaves byte-identical evidence in quarantine") {
    FakeFileSystem files;
    seed_three_chunks(files);
    corrupt_record(files.files[kPath], {0, 0});
    const std::string original = files.files.at(kPath);
    files.fail_activation = true;
    files.fail_rollback = true;
    RegionStore regions{files, kRoot};
    const auto failed = regions.recover_chunk(generated_chunk({0, 0}));
    REQUIRE_FALSE(failed.has_value());
    CHECK(failed.error().message.find("rollback also failed") !=
          std::string::npos);
    CHECK_FALSE(files.files.contains(kPath));
    CHECK(files.files.at(kPath + ".corrupt") == original);
  }
  SUBCASE("quarantine probing is bounded and never replaces old evidence") {
    FakeFileSystem files;
    seed_three_chunks(files);
    corrupt_record(files.files[kPath], {0, 0});
    const std::string original = files.files.at(kPath);
    for (unsigned index = 0; index < 1024; ++index) {
      std::string path = kPath + ".corrupt";
      if (index != 0) path += "." + std::to_string(index);
      files.files[std::move(path)] = "old evidence";
    }
    RegionStore regions{files, kRoot};
    const auto failed = regions.recover_chunk(generated_chunk({0, 0}));
    REQUIRE_FALSE(failed.has_value());
    CHECK(failed.error().code ==
          static_cast<std::int32_t>(RegionError::quarantine_failed));
    CHECK(files.files.at(kPath) == original);
    CHECK(files.files.at(kPath + ".corrupt.1023") == "old evidence");
    CHECK_FALSE(files.files.contains(kPath + ".corrupt.1024"));
    CHECK_FALSE(files.files.contains(kPath + ".recover"));
  }
}

TEST_CASE("recovery: malformed containers never salvage through bad offsets") {
  FakeFileSystem seeded;
  seed_three_chunks(seeded);
  const std::string valid = seeded.files.at(kPath);
  std::vector<std::string> malformed(6, valid);
  const std::size_t first = entry_offset({0, 0});
  const std::size_t second = entry_offset({1, 0});
  write_u32(malformed[0], second, read_u32(valid, second) + 1);
  write_u32(malformed[1], second + 4, 1);
  write_u32(malformed[2], second + 8, 1);
  write_u32(malformed[3], second,
            static_cast<std::uint32_t>(valid.size() + 1));
  write_u32(malformed[4], first, read_u32(valid, second));
  write_u32(malformed[4], first + 4, read_u32(valid, second + 4));
  write_u32(malformed[5], second, 0);

  for (std::size_t index = 0; index < malformed.size(); ++index) {
    CAPTURE(index);
    repair_directory(malformed[index]);
    FakeFileSystem files;
    files.files[kPath] = malformed[index];
    DirectRecoverySource recovering{files};
    const auto recovered = recovering.load({0, 0});
    REQUIRE(recovered.has_value());
    CHECK(recovering.generations == 1);
    CHECK(files.files.at(kPath + ".corrupt") == malformed[index]);
    CHECK(files.files.size() == 2);
    for (const ChunkCoord omitted_coord : {ChunkCoord{1, 0}, ChunkCoord{2, 0}}) {
      const auto omitted = recovering.source->load_saved(omitted_coord);
      REQUIRE_FALSE(omitted.has_value());
      CHECK(omitted.error().code ==
            static_cast<std::int32_t>(RegionError::not_found));
    }
  }
}

TEST_CASE("recovery: bounded truncation sweep preserves every damaged original") {
  FakeFileSystem seeded;
  seed_three_chunks(seeded);
  const std::string valid = seeded.files.at(kPath);
  const std::vector<std::size_t> lengths{
      0, 1, 4, 31, 32, kRegionDataOffset - 1, kRegionDataOffset,
      valid.size() - 1};
  for (const std::size_t length : lengths) {
    CAPTURE(length);
    FakeFileSystem files;
    files.files[kPath] = valid.substr(0, length);
    DirectRecoverySource recovering{files};
    const auto recovered = recovering.load({0, 0}, Block::glass);
    REQUIRE(recovered.has_value());
    CHECK(recovered->origin == ChunkOrigin::generated);
    CHECK(recovered->chunk.blocks == generated_chunk({0, 0}, Block::glass).blocks);
    CHECK(recovering.generations == 1);
    CHECK(files.files.at(kPath + ".corrupt") == valid.substr(0, length));
    CHECK(files.files.at(kPath).size() <= kMaxRegionFileBytes);
    CHECK(files.files.size() == 2);
    const auto omitted = recovering.source->load_saved({1, 0});
    REQUIRE_FALSE(omitted.has_value());
    CHECK(omitted.error().code ==
          static_cast<std::int32_t>(RegionError::not_found));
  }
}

TEST_CASE("recovery: bounded bit-flip sweep cannot crash or grow output") {
  FakeFileSystem seeded;
  seed_three_chunks(seeded);
  const std::string valid = seeded.files.at(kPath);
  const std::size_t record = read_u32(valid, entry_offset({0, 0}));
  const std::size_t record_length = read_u32(valid, entry_offset({0, 0}) + 4);
  REQUIRE(record_length > 0);

  constexpr std::size_t kIterations = 48;
  for (std::size_t i = 0; i < kIterations; ++i) {
    // Sixteen header/directory mutations plus thirty-two mutations confined to
    // the requested VXCH record guarantee that each iteration needs recovery.
    const std::size_t offset = i < 16
                                   ? (i * 773 + 13) % kRegionDataOffset
                                   : record + ((i * 131 + 7) % record_length);
    CAPTURE(i);
    CAPTURE(offset);
    FakeFileSystem files;
    files.files[kPath] = valid;
    files.files[kPath][offset] = static_cast<char>(
        files.files[kPath][offset] ^ static_cast<char>(1u << (i % 8)));
    const std::string damaged = files.files.at(kPath);
    DirectRecoverySource recovering{files};
    const auto recovered = recovering.load({0, 0});
    REQUIRE(recovered.has_value());
    CHECK(recovering.generations == 1);
    CHECK(files.files.at(kPath + ".corrupt") == damaged);
    CHECK(files.files.at(kPath).size() <= kMaxRegionFileBytes);
    CHECK(files.files.size() == 2);
  }
}

TEST_CASE("recovery: streamer adopts only after the distinct disk worker commits") {
  FakeFileSystem files;
  RegionStore regions{files, voxel::persistence::world_region_root(kIdentity.seed)};
  REQUIRE(regions.save_chunk(generated_chunk({0, 0}, Block::bricks)));
  REQUIRE(regions.save_chunk(generated_chunk({1, 0}, Block::stone)));
  const std::string path =
      voxel::persistence::world_region_root(kIdentity.seed) + "/r.0.0.vxr";
  corrupt_record(files.files[path], {0, 0});
  const std::string original = files.files.at(path);

  ChunkSaveService saver{files, kIdentity};
  SavedChunkSource source{
      files, voxel::persistence::world_region_root(kIdentity.seed), kIdentity,
      [&saver](const Chunk& replacement, const ws::core::Error& error) {
        return saver.recover_corrupt_chunk(replacement, error);
      }};
  ws::jobs::JobSystem jobs{1};
  voxel::ChunkStreamer::Config config;
  config.view_radius = 0;
  config.keep_radius = 0;
  config.max_requests_per_update = 1;
  config.max_completions_per_update = 1;
  config.max_in_flight = 1;
  voxel::ChunkStreamer streamer{jobs, {}, config};
  std::thread::id generation_thread{};
  int generations = 0;
  streamer.reset_source(
      [&](ChunkCoord coord, const ws::jobs::CancelToken& cancel) {
        return source.load_or_generate(
            coord, cancel,
            [&](ChunkCoord requested, const ws::jobs::CancelToken&)
                -> ws::core::Result<Chunk> {
              generation_thread = std::this_thread::get_id();
              ++generations;
              return generated_chunk(requested, Block::glass);
            });
      });
  World world;
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (streamer.stats().completions == 0 && streamer.stats().failures == 0 &&
         std::chrono::steady_clock::now() < deadline) {
    streamer.update(world, 0.0f, 0.0f);
    std::this_thread::yield();
  }
  CHECK(streamer.stats().failures == 0);
  REQUIRE(streamer.stats().completions == 1);
  const Chunk* adopted = world.find_chunk(0, 0);
  REQUIRE(adopted != nullptr);
  CHECK(adopted->blocks == generated_chunk({0, 0}, Block::glass).blocks);
  CHECK_FALSE(adopted->state.is_dirty(ws::world::DirtyFlag::kSave));
  CHECK(generations == 1);
  CHECK(generation_thread != std::this_thread::get_id());
  CHECK(files.recovery_thread != std::thread::id{});
  CHECK(files.recovery_thread != generation_thread);
  CHECK(files.recovery_thread != std::this_thread::get_id());
  CHECK(files.files.at(path + ".corrupt") == original);

  const auto notice = saver.take_recovery_notice();
  REQUIRE(notice.has_value());
  CHECK(notice->coord == ChunkCoord{0, 0});
  CHECK(notice->recovered_chunks == 1);
  CHECK(notice->quarantine_path == path + ".corrupt");
  CHECK_FALSE(notice->reason.empty());
  CHECK_FALSE(saver.take_recovery_notice().has_value());
  const auto healthy = source.load_saved({1, 0});
  if (!healthy) FAIL(healthy.error().message);
  REQUIRE(healthy.has_value());
  CHECK(healthy->blocks == generated_chunk({1, 0}, Block::stone).blocks);
}

TEST_CASE("recovery: managed world records durable quarantine evidence") {
  FakeFileSystem files;
  voxel::persistence::WorldCatalog catalog{files, "saves"};
  REQUIRE(catalog.load());
  auto entry = catalog.create("Managed recovery", kIdentity, 1234, 456);
  REQUIRE(entry.has_value());
  const std::string world_root = "saves/" + entry->path;
  const std::string region_root = world_root + "/regions";
  const std::string path = region_root + "/r.0.0.vxr";
  RegionStore regions{files, region_root};
  REQUIRE(regions.save_chunk(generated_chunk({0, 0}, Block::bricks)));
  corrupt_record(files.files[path], {0, 0});
  const std::string original = files.files.at(path);

  ChunkSaveService::Config config;
  config.world_root = world_root;
  config.manifest_path = "saves/worlds.json";
  config.world_id = entry->id;
  ChunkSaveService saver{files, kIdentity, config};
  auto recovered = saver.recover_corrupt_chunk(
      generated_chunk({0, 0}, Block::glass),
      ws::core::make_error(1, "test", "injected damaged chunk"));
  REQUIRE(recovered.has_value());
  CHECK(recovered->blocks == generated_chunk({0, 0}, Block::glass).blocks);
  CHECK(files.files.at(path + ".corrupt") == original);

  REQUIRE(catalog.load());
  const auto* indexed = catalog.find(entry->id);
  REQUIRE(indexed != nullptr);
  CHECK(std::find(indexed->files.begin(), indexed->files.end(),
                  "regions/r.0.0.vxr.corrupt") != indexed->files.end());
  CHECK(std::find_if(files.events.begin(), files.events.end(),
                     [](const std::string& event) {
                       return event == "write:saves/worlds.json";
                     }) != files.events.end());
}

TEST_CASE("recovery: failed commit produces no partial world adoption or notice") {
  FakeFileSystem files;
  RegionStore regions{files, voxel::persistence::world_region_root(kIdentity.seed)};
  REQUIRE(regions.save_chunk(generated_chunk({0, 0}, Block::bricks)));
  const std::string path =
      voxel::persistence::world_region_root(kIdentity.seed) + "/r.0.0.vxr";
  corrupt_record(files.files[path], {0, 0});
  const std::string original = files.files.at(path);
  files.fail_activation = true;

  ChunkSaveService saver{files, kIdentity};
  SavedChunkSource source{
      files, voxel::persistence::world_region_root(kIdentity.seed), kIdentity,
      [&saver](const Chunk& replacement, const ws::core::Error& error) {
        return saver.recover_corrupt_chunk(replacement, error);
      }};
  ws::jobs::JobSystem jobs{1};
  voxel::ChunkStreamer::Config config;
  config.view_radius = 0;
  config.keep_radius = 0;
  config.max_requests_per_update = 1;
  config.max_completions_per_update = 1;
  config.max_in_flight = 1;
  voxel::ChunkStreamer streamer{jobs, {}, config};
  streamer.reset_source(
      [&](ChunkCoord coord, const ws::jobs::CancelToken& cancel) {
        return source.load_or_generate(
            coord, cancel,
            [](ChunkCoord requested, const ws::jobs::CancelToken&)
                -> ws::core::Result<Chunk> { return generated_chunk(requested); });
      });
  World world;
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (streamer.stats().failures == 0 &&
         std::chrono::steady_clock::now() < deadline) {
    streamer.update(world, 0.0f, 0.0f);
    std::this_thread::yield();
  }
  REQUIRE(streamer.stats().failures == 1);
  CHECK(streamer.stats().completions == 0);
  CHECK(world.find_chunk(0, 0) == nullptr);
  CHECK_FALSE(saver.take_recovery_notice().has_value());
  CHECK(files.files.at(path) == original);
  CHECK_FALSE(files.files.contains(path + ".corrupt"));
}

TEST_CASE("recovery: concurrent incidents coalesce into one bounded notice") {
  FakeFileSystem files;
  const std::string root =
      voxel::persistence::world_region_root(kIdentity.seed);
  const std::string path = root + "/r.0.0.vxr";
  RegionStore regions{files, root};
  REQUIRE(regions.save_chunk(generated_chunk({0, 0}, Block::bricks)));
  REQUIRE(regions.save_chunk(generated_chunk({1, 0}, Block::stone)));
  corrupt_record(files.files[path], {0, 0});
  corrupt_record(files.files[path], {1, 0});
  const std::string original = files.files.at(path);
  files.synchronize_two_reads = true;
  files.synchronized_path = path;

  ChunkSaveService saver{files, kIdentity};
  SavedChunkSource source{
      files, root, kIdentity,
      [&saver](const Chunk& replacement, const ws::core::Error& error) {
        return saver.recover_corrupt_chunk(replacement, error);
      }};
  ws::jobs::JobSystem jobs{2};
  std::atomic<int> generations{0};
  const auto submit = [&](ChunkCoord coord) {
    return jobs.submit<ChunkLoad>(
        [&, coord](ws::jobs::JobContext& context) -> ws::core::Result<ChunkLoad> {
          return source.load_or_generate(
              coord, context.token(),
              [&](ChunkCoord requested, const ws::jobs::CancelToken&)
                  -> ws::core::Result<Chunk> {
                ++generations;
                return generated_chunk(requested, Block::glass);
              });
        });
  };
  auto first = submit({0, 0});
  auto second = submit({1, 0});
  (void)first.wait();
  (void)second.wait();
  auto first_result = first.take();
  auto second_result = second.take();
  if (!first_result) FAIL(first_result.error().message);
  if (!second_result) FAIL(second_result.error().message);
  REQUIRE(first_result.has_value());
  REQUIRE(second_result.has_value());
  CHECK(first_result->chunk.coord == ChunkCoord{0, 0});
  CHECK(second_result->chunk.coord == ChunkCoord{1, 0});
  CHECK(generations.load() == 2);
  CHECK(files.files.at(path + ".corrupt") == original);
  CHECK(files.files.contains(path + ".corrupt.1"));

  const auto notice = saver.take_recovery_notice();
  REQUIRE(notice.has_value());
  CHECK(notice->recovered_chunks == 2);
  CHECK_FALSE(saver.take_recovery_notice().has_value());
  REQUIRE(source.load_saved({0, 0}).has_value());
  REQUIRE(source.load_saved({1, 0}).has_value());
}

}  // namespace
