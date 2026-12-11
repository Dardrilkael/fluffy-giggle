// T3.2: sparse 32x32-chunk region files containing complete VXCH records.
// Every disk verb goes through ws::settings::FileSystem; one writer owns a
// region path and write() supplies its temporary-file + atomic replacement.

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include <ws/core/result.hpp>
#include <ws/settings/filesystem.hpp>
#include <ws/world/coords.hpp>

#include "persistence/chunk_codec.hpp"

namespace voxel::persistence {

inline constexpr std::uint16_t kRegionFormatVersion = 1;
inline constexpr std::int32_t kRegionSize = 32;
inline constexpr std::size_t kChunksPerRegion =
    static_cast<std::size_t>(kRegionSize) * static_cast<std::size_t>(kRegionSize);
inline constexpr std::size_t kRegionHeaderBytes = 32;
inline constexpr std::size_t kRegionEntryBytes = 12;
inline constexpr std::size_t kRegionDirectoryBytes =
    kChunksPerRegion * kRegionEntryBytes;
inline constexpr std::size_t kRegionDataOffset =
    kRegionHeaderBytes + kRegionDirectoryBytes;
inline constexpr std::size_t kMaxChunkRecordBytes =
    kChunkHeaderBytes + 32768u * 4u + kChunkMetadataBytes;
inline constexpr std::size_t kMaxRegionFileBytes =
    kRegionDataOffset + kChunksPerRegion * kMaxChunkRecordBytes;

enum class RegionError : std::int32_t {
  io = 1,
  not_found = 2,
  truncated = 3,
  bad_magic = 4,
  unsupported_version = 5,
  invalid_header = 6,
  invalid_dimensions = 7,
  invalid_directory = 8,
  invalid_chunk = 9,
  trailing_bytes = 10,
  temp_cleanup_failed = 11,
  quarantine_failed = 12,
  recovery_activate_failed = 13,
};

struct RegionLocation {
  ws::world::ChunkCoord region{};
  std::uint16_t slot = 0;
  std::uint8_t local_x = 0;
  std::uint8_t local_z = 0;
};

struct RegionRecovery {
  // False when a concurrent recovery already restored a compatible target.
  bool replaced = false;
  std::size_t preserved_chunks = 0;
  // Empty when no replacement was needed or the active file had disappeared.
  // A successful quarantine otherwise holds the original bytes, never a rewrite.
  std::string quarantine_path;
};

[[nodiscard]] constexpr RegionLocation region_location(
    ws::world::ChunkCoord chunk) noexcept {
  const auto local_x = ws::world::floor_mod(chunk.x, kRegionSize);
  const auto local_z = ws::world::floor_mod(chunk.z, kRegionSize);
  return RegionLocation{
      ws::world::ChunkCoord{ws::world::floor_div(chunk.x, kRegionSize),
                            ws::world::floor_div(chunk.z, kRegionSize)},
      static_cast<std::uint16_t>(local_z * kRegionSize + local_x),
      static_cast<std::uint8_t>(local_x),
      static_cast<std::uint8_t>(local_z)};
}

[[nodiscard]] std::string region_filename(
    ws::world::ChunkCoord region);

class RegionStore {
public:
  RegionStore(ws::settings::FileSystem& files, std::string root);

  // A missing region file or empty slot answers RegionError::not_found.
  // Directory/container corruption is never presented as an absent chunk.
  [[nodiscard]] ws::core::Result<Chunk> load_chunk(
      ws::world::ChunkCoord coord) const;

  // Rebuild the complete region in deterministic slot order, replacing one
  // complete VXCH record. Existing records are validated before any write.
  // FileSystem::write performs the atomic temporary-file replacement.
  [[nodiscard]] ws::core::Status save_chunk(const Chunk& chunk);

  // T3.5: build and validate the complete replacement before touching the
  // active path. Healthy decodable records survive; damaged records other than
  // the requested target are omitted for their own later saved-first recovery.
  // The original file moves byte-for-byte to a fresh .corrupt[.n] sibling via
  // atomic rename. A failed activation attempts to restore that original path.
  [[nodiscard]] ws::core::Result<RegionRecovery> recover_chunk(
      const Chunk& replacement);

private:
  [[nodiscard]] std::string path_for(ws::world::ChunkCoord region) const;

  ws::settings::FileSystem& files_;
  std::string root_;
};

}  // namespace voxel::persistence
