#include "persistence/region_store.hpp"

#include <array>
#include <bit>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace voxel::persistence {
namespace {

struct RegionEntry {
  std::uint32_t offset = 0;
  std::uint32_t length = 0;
};

struct ParsedRegion {
  std::array<RegionEntry, kChunksPerRegion> entries{};
};

struct RegionBytes {
  std::string bytes;
  ParsedRegion parsed;
};

[[nodiscard]] ws::core::unexpected<ws::core::Error> fail(
    RegionError code, std::string message) {
  return ws::core::fail(static_cast<std::int32_t>(code),
                        "voxel.region", std::move(message));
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

[[nodiscard]] std::span<const std::uint8_t> as_bytes(
    std::string_view bytes) {
  return std::span<const std::uint8_t>{
      reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size()};
}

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

[[nodiscard]] ws::world::ChunkCoord chunk_coord(
    ws::world::ChunkCoord region, std::size_t slot) {
  return ws::world::ChunkCoord{
      region.x * kRegionSize + static_cast<std::int32_t>(slot % kRegionSize),
      region.z * kRegionSize + static_cast<std::int32_t>(slot / kRegionSize)};
}

[[nodiscard]] ws::core::Result<ParsedRegion> parse_region(
    std::span<const std::uint8_t> bytes, ws::world::ChunkCoord expected_region) {
  if (bytes.size() < kRegionHeaderBytes) {
    return fail(RegionError::truncated, "region header is truncated");
  }
  if (bytes[0] != 'V' || bytes[1] != 'X' || bytes[2] != 'R' ||
      bytes[3] != 'G') {
    return fail(RegionError::bad_magic, "region magic is not VXRG");
  }
  if (read_u16(bytes, 4) != kRegionFormatVersion) {
    return fail(RegionError::unsupported_version,
                "region format version is unsupported");
  }
  if (read_u16(bytes, 6) != kRegionHeaderBytes ||
      read_u16(bytes, 20) != kChunksPerRegion ||
      read_u16(bytes, 22) != kRegionEntryBytes) {
    return fail(RegionError::invalid_header,
                "region header or directory shape is invalid");
  }
  if (read_u16(bytes, 8) != kRegionSize ||
      read_u16(bytes, 10) != kRegionSize) {
    return fail(RegionError::invalid_dimensions,
                "region dimensions are not 32x32 chunks");
  }
  const ws::world::ChunkCoord stored_region{
      std::bit_cast<std::int32_t>(read_u32(bytes, 12)),
      std::bit_cast<std::int32_t>(read_u32(bytes, 16))};
  if (stored_region != expected_region) {
    return fail(RegionError::invalid_header,
                "region identity does not match its path");
  }
  if (bytes.size() < kRegionDataOffset) {
    return fail(RegionError::truncated, "region directory is truncated");
  }

  const std::size_t payload_bytes = read_u32(bytes, 24);
  if (payload_bytes > kMaxRegionFileBytes - kRegionDataOffset) {
    return fail(RegionError::invalid_header,
                "region payload exceeds the bounded v1 maximum");
  }
  const std::size_t expected_size = kRegionDataOffset + payload_bytes;
  if (bytes.size() < expected_size) {
    return fail(RegionError::truncated, "region payload is truncated");
  }
  if (bytes.size() > expected_size) {
    return fail(RegionError::trailing_bytes,
                "region has bytes after its declared payload");
  }

  // The checksum covers the header with its own field zero plus the complete
  // fixed directory. Each embedded VXCH record has its own payload checksum.
  // One bounded 12,320-byte copy clears the checksum field for verification.
  std::vector<std::uint8_t> checked(bytes.begin(),
                                    bytes.begin() + kRegionDataOffset);
  checked[28] = checked[29] = checked[30] = checked[31] = 0;
  if (read_u32(bytes, 28) != crc32(checked)) {
    return fail(RegionError::invalid_directory,
                "region header/directory checksum mismatch");
  }

  ParsedRegion parsed;
  std::size_t expected_offset = kRegionDataOffset;
  for (std::size_t slot = 0; slot < kChunksPerRegion; ++slot) {
    const std::size_t entry_offset = kRegionHeaderBytes + slot * kRegionEntryBytes;
    const std::uint32_t offset = read_u32(bytes, entry_offset);
    const std::uint32_t length = read_u32(bytes, entry_offset + 4);
    if (read_u32(bytes, entry_offset + 8) != 0u) {
      return fail(RegionError::invalid_directory,
                  "region directory reserved field is nonzero");
    }
    if (offset == 0u && length == 0u) continue;
    if (offset == 0u || length < kChunkHeaderBytes ||
        length > kMaxChunkRecordBytes) {
      return fail(RegionError::invalid_directory,
                  "region directory contains an invalid empty/record entry");
    }
    if (offset != expected_offset) {
      return fail(RegionError::invalid_directory,
                  "region records are not contiguous in canonical slot order");
    }
    if (length > bytes.size() - expected_offset) {
      return fail(RegionError::truncated,
                  "region directory points beyond the available payload");
    }
    parsed.entries[slot] = RegionEntry{offset, length};
    expected_offset += length;
  }
  if (expected_offset != bytes.size()) {
    return fail(RegionError::invalid_directory,
                "region directory lengths disagree with the payload length");
  }
  return parsed;
}

[[nodiscard]] ws::core::Result<Chunk> decode_record(
    std::span<const std::uint8_t> bytes, ws::world::ChunkCoord expected_chunk) {
  auto decoded = decode_chunk(bytes);
  if (!decoded) {
    return fail(RegionError::invalid_chunk,
                "embedded VXCH record is invalid: " + decoded.error().message);
  }
  if (decoded->coord != expected_chunk) {
    return fail(RegionError::invalid_chunk,
                "embedded VXCH coordinates disagree with its region slot");
  }
  return decoded;
}

[[nodiscard]] ws::core::Result<RegionBytes> read_region(
    const ws::settings::FileSystem& files, const std::string& path,
    ws::world::ChunkCoord expected_region) {
  if (!files.exists(path)) {
    return fail(RegionError::not_found, "region file does not exist: " + path);
  }
  auto read = files.read(path);
  if (!read) {
    return fail(RegionError::io,
                "region read failed for '" + path + "': " + read.error().message);
  }
  if (read->size() > kMaxRegionFileBytes) {
    return fail(RegionError::invalid_header,
                "region file exceeds the bounded v1 maximum");
  }
  auto parsed = parse_region(as_bytes(*read), expected_region);
  if (!parsed) {
    return ws::core::unexpected<ws::core::Error>(std::move(parsed.error()));
  }
  return RegionBytes{std::move(*read), std::move(*parsed)};
}

[[nodiscard]] std::vector<std::uint8_t> build_region(
    ws::world::ChunkCoord region, const RegionBytes* previous,
    std::size_t replacement_slot, std::span<const std::uint8_t> replacement) {
  std::vector<std::uint8_t> out(kRegionDataOffset, 0);
  out[0] = 'V';
  out[1] = 'X';
  out[2] = 'R';
  out[3] = 'G';
  write_u16(out, 4, kRegionFormatVersion);
  write_u16(out, 6, static_cast<std::uint16_t>(kRegionHeaderBytes));
  write_u16(out, 8, static_cast<std::uint16_t>(kRegionSize));
  write_u16(out, 10, static_cast<std::uint16_t>(kRegionSize));
  write_u32(out, 12, static_cast<std::uint32_t>(region.x));
  write_u32(out, 16, static_cast<std::uint32_t>(region.z));
  write_u16(out, 20, static_cast<std::uint16_t>(kChunksPerRegion));
  write_u16(out, 22, static_cast<std::uint16_t>(kRegionEntryBytes));

  const auto old_bytes = previous != nullptr ? as_bytes(previous->bytes)
                                             : std::span<const std::uint8_t>{};
  for (std::size_t slot = 0; slot < kChunksPerRegion; ++slot) {
    std::span<const std::uint8_t> record;
    if (slot == replacement_slot) {
      record = replacement;
    } else if (previous != nullptr && previous->parsed.entries[slot].length != 0u) {
      const auto entry = previous->parsed.entries[slot];
      record = old_bytes.subspan(entry.offset, entry.length);
    }
    if (record.empty()) continue;
    const std::size_t entry_offset = kRegionHeaderBytes + slot * kRegionEntryBytes;
    write_u32(out, entry_offset, static_cast<std::uint32_t>(out.size()));
    write_u32(out, entry_offset + 4, static_cast<std::uint32_t>(record.size()));
    out.insert(out.end(), record.begin(), record.end());
  }
  write_u32(out, 24, static_cast<std::uint32_t>(out.size() - kRegionDataOffset));
  // Byte 28..31 are still zero, exactly as the wire checksum rule requires.
  write_u32(out, 28, crc32(std::span<const std::uint8_t>(
                              out.data(), kRegionDataOffset)));
  return out;
}

}  // namespace

std::string region_filename(ws::world::ChunkCoord region) {
  return "r." + std::to_string(region.x) + "." + std::to_string(region.z) +
         ".vxr";
}

RegionStore::RegionStore(ws::settings::FileSystem& files, std::string root)
    : files_(files), root_(std::move(root)) {}

std::string RegionStore::path_for(ws::world::ChunkCoord region) const {
  if (root_.empty()) return region_filename(region);
  const char last = root_.back();
  return root_ + (last == '/' || last == '\\' ? "" : "/") +
         region_filename(region);
}

ws::core::Result<Chunk> RegionStore::load_chunk(
    ws::world::ChunkCoord coord) const {
  const auto location = region_location(coord);
  auto region = read_region(files_, path_for(location.region), location.region);
  if (!region) {
    return ws::core::unexpected<ws::core::Error>(std::move(region.error()));
  }
  const auto entry = region->parsed.entries[location.slot];
  if (entry.length == 0u) {
    return fail(RegionError::not_found,
                "region slot is empty for the requested chunk");
  }
  const auto record = as_bytes(region->bytes).subspan(entry.offset, entry.length);
  return decode_record(record, coord);
}

ws::core::Status RegionStore::save_chunk(const Chunk& chunk) {
  auto encoded = encode_chunk(chunk);
  if (!encoded) {
    return fail(RegionError::invalid_chunk,
                "cannot encode chunk for region save: " + encoded.error().message);
  }

  const auto location = region_location(chunk.coord);
  const std::string path = path_for(location.region);
  const std::string temp_path = path + ".tmp";
  if (files_.exists(temp_path) && !files_.remove(temp_path)) {
    return fail(RegionError::temp_cleanup_failed,
                "cannot remove stale region temporary file: " + temp_path);
  }

  std::optional<RegionBytes> previous;
  if (files_.exists(path)) {
    auto loaded = read_region(files_, path, location.region);
    if (!loaded) {
      return ws::core::unexpected<ws::core::Error>(std::move(loaded.error()));
    }
    // Never replace a region containing an invalid old record. T3.5 owns
    // quarantine/regeneration; this writer preserves the evidence byte-for-byte.
    for (std::size_t slot = 0; slot < kChunksPerRegion; ++slot) {
      const auto entry = loaded->parsed.entries[slot];
      if (entry.length == 0u) continue;
      auto decoded = decode_record(
          as_bytes(loaded->bytes).subspan(entry.offset, entry.length),
          chunk_coord(location.region, slot));
      if (!decoded) {
        return ws::core::unexpected<ws::core::Error>(std::move(decoded.error()));
      }
    }
    previous = std::move(*loaded);
  }

  const auto output = build_region(location.region,
                                   previous ? &*previous : nullptr,
                                   location.slot, *encoded);
  const auto written = files_.write(
      path, std::string_view{reinterpret_cast<const char*>(output.data()),
                             output.size()});
  if (!written) {
    std::string message =
        "region atomic write failed for '" + path + "': " + written.error().message;
    if (files_.exists(temp_path) && !files_.remove(temp_path)) {
      message += "; temporary-file cleanup also failed";
    }
    return fail(RegionError::io, std::move(message));
  }
  return {};
}

}  // namespace voxel::persistence
