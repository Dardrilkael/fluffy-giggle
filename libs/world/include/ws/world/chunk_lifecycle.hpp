#pragma once

// ws::world - the chunk lifecycle vocabulary. This is the state of ONE
// address, not a container: the directory owns the cells, a streamer owns
// the absent/requested/generating entries, and the consumer decides when a
// transition is due. Keeping the legal edges here stops each of those
// owners inventing a different meaning for "resident" or "evictable".

#include <cstdint>
#include <string_view>

namespace ws::world {

enum class ChunkLifecycle : std::uint8_t {
  kAbsent = 0,
  kRequested,
  kGenerating,
  kResident,
  kDirty,
  kMeshing,
  kReadyToUpload,
  kSaving,
  kEvictable,
  kCount_,
};

[[nodiscard]] constexpr std::string_view describe(
    ChunkLifecycle state) noexcept {
  switch (state) {
    case ChunkLifecycle::kAbsent: return "absent";
    case ChunkLifecycle::kRequested: return "requested";
    case ChunkLifecycle::kGenerating: return "generating";
    case ChunkLifecycle::kResident: return "resident";
    case ChunkLifecycle::kDirty: return "dirty";
    case ChunkLifecycle::kMeshing: return "meshing";
    case ChunkLifecycle::kReadyToUpload: return "ready to upload";
    case ChunkLifecycle::kSaving: return "saving";
    case ChunkLifecycle::kEvictable: return "evictable";
    case ChunkLifecycle::kCount_: break;
  }
  return "unknown chunk lifecycle";
}

// Legal edges, including the cancellation paths that a real streamer needs:
// a queued request can be forgotten, generation can be discarded, and a
// dirty/meshing/ready chunk can become evictable once its consumer has
// cancelled or reclaimed that pass. Saving is deliberately NOT cancellable
// into eviction here: persistence must finish (or the caller must keep the
// cells) before the last copy can be dropped.
[[nodiscard]] constexpr bool can_transition(ChunkLifecycle from,
                                            ChunkLifecycle to) noexcept {
  if (from == to) return false;
  switch (from) {
    case ChunkLifecycle::kAbsent:
      return to == ChunkLifecycle::kRequested;
    case ChunkLifecycle::kRequested:
      return to == ChunkLifecycle::kGenerating ||
             to == ChunkLifecycle::kAbsent;
    case ChunkLifecycle::kGenerating:
      return to == ChunkLifecycle::kResident ||
             to == ChunkLifecycle::kAbsent;
    case ChunkLifecycle::kResident:
      return to == ChunkLifecycle::kDirty ||
             to == ChunkLifecycle::kEvictable;
    case ChunkLifecycle::kDirty:
      return to == ChunkLifecycle::kMeshing ||
             to == ChunkLifecycle::kSaving ||
             to == ChunkLifecycle::kEvictable;
    case ChunkLifecycle::kMeshing:
      return to == ChunkLifecycle::kReadyToUpload ||
             to == ChunkLifecycle::kDirty ||
             to == ChunkLifecycle::kEvictable;
    case ChunkLifecycle::kReadyToUpload:
      return to == ChunkLifecycle::kResident ||
             to == ChunkLifecycle::kDirty ||
             to == ChunkLifecycle::kSaving ||
             to == ChunkLifecycle::kEvictable;
    case ChunkLifecycle::kSaving:
      return to == ChunkLifecycle::kResident ||
             to == ChunkLifecycle::kDirty;
    case ChunkLifecycle::kEvictable:
      return to == ChunkLifecycle::kResident ||
             to == ChunkLifecycle::kAbsent;
    case ChunkLifecycle::kCount_:
      break;
  }
  return false;
}

// Applies a legal edge and leaves an illegal transition untouched. This is
// the only mutation helper; consumers still decide WHICH edge is due.
constexpr bool transition(ChunkLifecycle& state,
                          ChunkLifecycle to) noexcept {
  if (!can_transition(state, to)) return false;
  state = to;
  return true;
}

// True once a generator owns a cell payload. Requested is only an intention;
// the other states through evictable have cells somewhere (worker-owned
// while generating, world-owned thereafter).
[[nodiscard]] constexpr bool has_cells(ChunkLifecycle state) noexcept {
  return state >= ChunkLifecycle::kGenerating &&
         state < ChunkLifecycle::kCount_;
}

// Work that must finish or be cancelled before the address is quiescent.
[[nodiscard]] constexpr bool is_in_flight(ChunkLifecycle state) noexcept {
  return state == ChunkLifecycle::kRequested ||
         state == ChunkLifecycle::kGenerating ||
         state == ChunkLifecycle::kMeshing ||
         state == ChunkLifecycle::kSaving;
}

}  // namespace ws::world
