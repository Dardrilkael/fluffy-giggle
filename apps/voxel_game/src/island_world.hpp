#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace voxel {

struct IslandDescriptor {
  std::int64_t cell_x = 0;
  std::int64_t cell_z = 0;
  std::int64_t origin_x = 0;
  std::int64_t origin_z = 0;
  std::uint64_t seed = 0;

  friend bool operator==(const IslandDescriptor&,
                         const IslandDescriptor&) = default;
};

struct IslandIntersections {
  std::array<IslandDescriptor, 4> values{};
  std::size_t count = 0;
  bool overflow = false;

  [[nodiscard]] bool empty() const noexcept { return count == 0; }
  [[nodiscard]] std::size_t size() const noexcept { return count; }
  [[nodiscard]] const IslandDescriptor& front() const noexcept {
    return values[0];
  }
  [[nodiscard]] const IslandDescriptor* begin() const noexcept {
    return values.data();
  }
  [[nodiscard]] const IslandDescriptor* end() const noexcept {
    return values.data() + count;
  }
};

class IslandLayout {
 public:
  static constexpr std::int64_t kIslandSize = 4096;
  static constexpr std::int64_t kCellPitch = 8192;
  static constexpr std::int64_t kPositionJitter = 1024;
  static constexpr std::int64_t kMinimumOceanGap =
      kCellPitch - kIslandSize - 2 * kPositionJitter;
  static constexpr std::int64_t kForcedOceanRim = 128;
  static constexpr std::int64_t kCoastalRamp = 384;
  static constexpr std::uint32_t kOccupancyPercent = 62;

  explicit IslandLayout(std::uint64_t world_seed) noexcept
      : world_seed_(world_seed) {}

  [[nodiscard]] std::uint64_t world_seed() const noexcept {
    return world_seed_;
  }

  // Cell (0,0) is guaranteed, so every new world has a starting island.
  // Other cells are selected only by a stable hash of seed and cell address.
  [[nodiscard]] std::optional<IslandDescriptor> cell(
      std::int64_t cell_x, std::int64_t cell_z) const noexcept;

  // Fixed-capacity result: a chunk plus halo can intersect at most four
  // candidate cells. No per-chunk heap allocation is needed for lookup.
  [[nodiscard]] IslandIntersections intersecting(
      std::int64_t min_x, std::int64_t min_z,
      std::int64_t max_x, std::int64_t max_z) const noexcept;

  [[nodiscard]] static constexpr std::int64_t floor_div(
      std::int64_t value, std::int64_t divisor) noexcept {
    const std::int64_t quotient = value / divisor;
    const std::int64_t remainder = value % divisor;
    return remainder < 0 ? quotient - 1 : quotient;
  }

 private:
  std::uint64_t world_seed_ = 0;
};

}  // namespace voxel
