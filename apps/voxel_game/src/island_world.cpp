#include "island_world.hpp"

#include <algorithm>
#include <limits>

namespace voxel {
namespace {

[[nodiscard]] constexpr std::uint64_t mix64(std::uint64_t value) noexcept {
  value += 0x9E3779B97F4A7C15ull;
  value = (value ^ (value >> 30u)) * 0xBF58476D1CE4E5B9ull;
  value = (value ^ (value >> 27u)) * 0x94D049BB133111EBull;
  return value ^ (value >> 31u);
}

[[nodiscard]] constexpr std::int64_t saturating_add(
    std::int64_t value, std::int64_t delta) noexcept {
  if (delta > 0 && value > std::numeric_limits<std::int64_t>::max() - delta) {
    return std::numeric_limits<std::int64_t>::max();
  }
  if (delta < 0 && value < std::numeric_limits<std::int64_t>::min() - delta) {
    return std::numeric_limits<std::int64_t>::min();
  }
  return value + delta;
}

[[nodiscard]] constexpr bool multiply_cell(
    std::int64_t cell, std::int64_t pitch,
    std::int64_t& result) noexcept {
  if (cell > std::numeric_limits<std::int64_t>::max() / pitch ||
      cell < std::numeric_limits<std::int64_t>::min() / pitch) {
    return false;
  }
  result = cell * pitch;
  return true;
}

}  // namespace

std::optional<IslandDescriptor> IslandLayout::cell(
    std::int64_t cell_x, std::int64_t cell_z) const noexcept {
  const auto x_bits = static_cast<std::uint64_t>(cell_x);
  const auto z_bits = static_cast<std::uint64_t>(cell_z);
  const std::uint64_t key = mix64(
      world_seed_ ^ mix64(x_bits + 0x632BE59BD9B4E019ull) ^
      mix64(z_bits + 0x8CB92BA72F3D8DD7ull));

  if ((cell_x != 0 || cell_z != 0) &&
      mix64(key ^ 0xD1B54A32D192ED03ull) % 100u >= kOccupancyPercent) {
    return std::nullopt;
  }

  std::int64_t base_x = 0;
  std::int64_t base_z = 0;
  if (!multiply_cell(cell_x, kCellPitch, base_x) ||
      !multiply_cell(cell_z, kCellPitch, base_z)) {
    return std::nullopt;
  }

  constexpr std::uint64_t kJitterRange =
      static_cast<std::uint64_t>(2 * kPositionJitter + 1);
  const std::int64_t jitter_x = static_cast<std::int64_t>(
      mix64(key ^ 0xA24BAED4963EE407ull) % kJitterRange) -
      kPositionJitter;
  const std::int64_t jitter_z = static_cast<std::int64_t>(
      mix64(key ^ 0x9FB21C651E98DF25ull) % kJitterRange) -
      kPositionJitter;

  if ((jitter_x > 0 &&
       base_x > std::numeric_limits<std::int64_t>::max() - jitter_x) ||
      (jitter_x < 0 &&
       base_x < std::numeric_limits<std::int64_t>::min() - jitter_x) ||
      (jitter_z > 0 &&
       base_z > std::numeric_limits<std::int64_t>::max() - jitter_z) ||
      (jitter_z < 0 &&
       base_z < std::numeric_limits<std::int64_t>::min() - jitter_z)) {
    return std::nullopt;
  }

  const std::int64_t center_x = base_x + jitter_x;
  const std::int64_t center_z = base_z + jitter_z;
  constexpr std::int64_t kHalf = kIslandSize / 2;
  if (center_x < std::numeric_limits<std::int64_t>::min() + kHalf ||
      center_z < std::numeric_limits<std::int64_t>::min() + kHalf ||
      center_x > std::numeric_limits<std::int64_t>::max() - kHalf ||
      center_z > std::numeric_limits<std::int64_t>::max() - kHalf) {
    return std::nullopt;
  }

  return IslandDescriptor{
      cell_x, cell_z, center_x - kHalf, center_z - kHalf,
      mix64(key ^ 0xDB4F0B9175AE2165ull)};
}

IslandIntersections IslandLayout::intersecting(
    std::int64_t min_x, std::int64_t min_z,
    std::int64_t max_x, std::int64_t max_z) const noexcept {
  IslandIntersections result;
  if (min_x >= max_x || min_z >= max_z) return result;

  // An island's rectangle can extend at most 3072 blocks beyond its cell
  // origin (half-size plus the maximum deterministic jitter).
  constexpr std::int64_t kExtent = kIslandSize / 2 + kPositionJitter;
  const auto first_x = floor_div(
      saturating_add(min_x, -kExtent), kCellPitch);
  const auto last_x = floor_div(
      saturating_add(saturating_add(max_x, -1), kExtent), kCellPitch);
  const auto first_z = floor_div(
      saturating_add(min_z, -kExtent), kCellPitch);
  const auto last_z = floor_div(
      saturating_add(saturating_add(max_z, -1), kExtent), kCellPitch);

  // This API is for chunk/halo-sized windows. Refuse an accidental broad
  // query rather than doing work proportional to an unbounded map rectangle.
  if (last_x < first_x || last_z < first_z ||
      first_x == std::numeric_limits<std::int64_t>::max() ||
      first_z == std::numeric_limits<std::int64_t>::max() ||
      last_x > first_x + 1 || last_z > first_z + 1) {
    result.overflow = true;
    return result;
  }

  for (std::int64_t z = first_z;; ++z) {
    for (std::int64_t x = first_x;; ++x) {
      if (const auto island = cell(x, z)) {
        const std::int64_t island_max_x = island->origin_x + kIslandSize;
        const std::int64_t island_max_z = island->origin_z + kIslandSize;
        if (island->origin_x < max_x && island_max_x > min_x &&
            island->origin_z < max_z && island_max_z > min_z) {
          if (result.count == result.values.size()) {
            result.overflow = true;
            result.count = 0;
            return result;
          }
          result.values[result.count++] = *island;
        }
      }
      if (x == last_x) break;
    }
    if (z == last_z) break;
  }

  std::sort(result.values.begin(), result.values.begin() +
                static_cast<std::ptrdiff_t>(result.count),
            [](const IslandDescriptor& a, const IslandDescriptor& b) {
    if (a.cell_z != b.cell_z) return a.cell_z < b.cell_z;
    return a.cell_x < b.cell_x;
  });
  return result;
}

}  // namespace voxel
