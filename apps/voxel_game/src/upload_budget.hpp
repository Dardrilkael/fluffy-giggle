#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace voxel {

// Per-update payload admission, separate from mesh-job and staging queue caps.
// Unspent bytes carry up to a bounded reserve. One oversized result may enter
// as an update's first result so a section can never starve behind the cap.
struct MeshUploadBudget {
  std::uint64_t bytes_per_update = 1024u * 1024u;
  std::uint64_t max_carried_bytes = 4u * 1024u * 1024u;
  std::size_t max_results = 8;
  std::uint64_t available_bytes = 0;
  std::size_t admitted_results = 0;

  void begin_update() {
    available_bytes = std::min(available_bytes, max_carried_bytes);
    available_bytes = bytes_per_update > max_carried_bytes - available_bytes
                          ? max_carried_bytes
                          : available_bytes + bytes_per_update;
    admitted_results = 0;
  }

  [[nodiscard]] bool admit(std::uint64_t bytes) {
    if (admitted_results >= max_results) return false;
    if (bytes > available_bytes && admitted_results != 0) return false;
    available_bytes = bytes < available_bytes ? available_bytes - bytes : 0;
    ++admitted_results;
    return true;
  }
};

[[nodiscard]] constexpr std::uint64_t saturating_add_bytes(
    std::uint64_t left, std::uint64_t right) {
  return right > UINT64_MAX - left ? UINT64_MAX : left + right;
}

}  // namespace voxel
