#pragma once

// ws::world - per-chunk bookkeeping: what a chunk owes, and whether it
// changed since a job last looked at it.
//
// Two separate facts, deliberately not folded into one number:
//
//   * revision - a monotonic counter bumped on every content change. An
//     async job (mesh, save, light) records the revision it started from;
//     when it finishes, a mismatch means the cells moved underneath it
//     and the result is discarded rather than uploaded.
//   * dirty flags - WHICH downstream passes still need to run. Editing a
//     chunk twice before the mesher wakes leaves it dirty once, not
//     twice, and only the first edit bumps the revision.
//
// The game already runs this shape (the async mesher coalesces on
// revision and publishes the newest); this is the headless form of it.

#include <cstdint>
#include <type_traits>

#include <ws/world/chunk_lifecycle.hpp>

namespace ws::world {

// The downstream passes a chunk can owe. Bitwise-combinable.
enum class DirtyFlag : std::uint32_t {
  kNone = 0,
  kMesh = 1u << 0,   // geometry out of date vs the cells
  kSave = 1u << 1,   // content differs from what persistence holds
  kLight = 1u << 2,  // light values need re-propagation
};

[[nodiscard]] constexpr DirtyFlag operator|(DirtyFlag left,
                                            DirtyFlag right) noexcept {
  return static_cast<DirtyFlag>(static_cast<std::uint32_t>(left) |
                                static_cast<std::uint32_t>(right));
}

[[nodiscard]] constexpr DirtyFlag operator&(DirtyFlag left,
                                            DirtyFlag right) noexcept {
  return static_cast<DirtyFlag>(static_cast<std::uint32_t>(left) &
                                static_cast<std::uint32_t>(right));
}

[[nodiscard]] constexpr DirtyFlag operator~(DirtyFlag flag) noexcept {
  return static_cast<DirtyFlag>(~static_cast<std::uint32_t>(flag));
}

constexpr DirtyFlag& operator|=(DirtyFlag& left, DirtyFlag right) noexcept {
  left = left | right;
  return left;
}

constexpr DirtyFlag& operator&=(DirtyFlag& left, DirtyFlag right) noexcept {
  left = left & right;
  return left;
}

// One chunk's bookkeeping, kept beside its cells by whichever store owns
// it. Trivially copyable: a store hands these out by value freely.
struct ChunkState {
  std::uint64_t revision = 0;
  DirtyFlag dirty = DirtyFlag::kNone;
  // Absent is the correct default for a not-yet-loaded payload. A directory
  // consumer moves it to resident when it deliberately loads the chunk.
  ChunkLifecycle lifecycle = ChunkLifecycle::kAbsent;

  // Marks the flags dirty and bumps the revision ONCE, for the flags that
  // were not already set. Re-marking an already-dirty flag is a no-op: two
  // edits before the pass runs are one revision, and a job that started
  // after the first edit must not decide its result is stale because of
  // the second.
  constexpr void mark_dirty(DirtyFlag flags) noexcept {
    const auto already = static_cast<std::uint32_t>(dirty);
    const auto wanted = static_cast<std::uint32_t>(flags);
    if ((already & wanted) != wanted) {
      ++revision;
    }
    dirty = static_cast<DirtyFlag>(already | wanted);
  }

  // Clears the flags once their pass has run. Never touches the revision:
  // clearing is not a content change.
  constexpr void clear_dirty(DirtyFlag flags) noexcept {
    dirty = static_cast<DirtyFlag>(static_cast<std::uint32_t>(dirty) &
                                   ~static_cast<std::uint32_t>(flags));
  }

  [[nodiscard]] constexpr bool is_dirty(DirtyFlag flag) const noexcept {
    return (static_cast<std::uint32_t>(dirty) &
            static_cast<std::uint32_t>(flag)) != 0u;
  }

  [[nodiscard]] constexpr bool any_dirty() const noexcept {
    return static_cast<std::uint32_t>(dirty) != 0u;
  }

  // A content change that owes no pass (an edit meshed inline): the
  // revision still moves, so a job holding the old one discards.
  constexpr void bump_revision() noexcept { ++revision; }
};

}  // namespace ws::world