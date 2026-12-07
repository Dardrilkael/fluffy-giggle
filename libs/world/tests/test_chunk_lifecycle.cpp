// No DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN here - test_coords.cpp owns
// doctest's main for the ws::world suite.
#include <array>
#include <cstdint>
#include <ostream>
#include <string_view>

#include <doctest/doctest.h>

#include <ws/world/chunk_lifecycle.hpp>

using ws::world::ChunkLifecycle;
using ws::world::can_transition;
using ws::world::describe;
using ws::world::has_cells;
using ws::world::is_in_flight;
using ws::world::transition;

namespace {

constexpr auto kStates = std::array{
    ChunkLifecycle::kAbsent,       ChunkLifecycle::kRequested,
    ChunkLifecycle::kGenerating,   ChunkLifecycle::kResident,
    ChunkLifecycle::kDirty,        ChunkLifecycle::kMeshing,
    ChunkLifecycle::kReadyToUpload, ChunkLifecycle::kSaving,
    ChunkLifecycle::kEvictable,
};

constexpr std::size_t index_of(ChunkLifecycle state) {
  return static_cast<std::size_t>(state);
}

}  // namespace

static_assert(kStates.size() ==
              static_cast<std::size_t>(ChunkLifecycle::kCount_));

TEST_CASE("chunk lifecycle: every state has a stable description") {
  const auto expected = std::array<std::string_view, kStates.size()>{
      "absent", "requested", "generating", "resident", "dirty",
      "meshing", "ready to upload", "saving", "evictable"};
  for (const auto state : kStates) {
    CHECK(describe(state) == expected[index_of(state)]);
    CHECK_FALSE(describe(state).empty());
  }
  CHECK(describe(ChunkLifecycle::kCount_) == "unknown chunk lifecycle");
  CHECK(describe(static_cast<ChunkLifecycle>(255)) ==
        "unknown chunk lifecycle");
}

TEST_CASE("chunk lifecycle: the legal edge set is exact") {
  struct Edge { ChunkLifecycle from; ChunkLifecycle to; };
  const auto legal = std::array{
      Edge{ChunkLifecycle::kAbsent, ChunkLifecycle::kRequested},
      Edge{ChunkLifecycle::kRequested, ChunkLifecycle::kGenerating},
      Edge{ChunkLifecycle::kRequested, ChunkLifecycle::kAbsent},
      Edge{ChunkLifecycle::kGenerating, ChunkLifecycle::kResident},
      Edge{ChunkLifecycle::kGenerating, ChunkLifecycle::kAbsent},
      Edge{ChunkLifecycle::kResident, ChunkLifecycle::kDirty},
      Edge{ChunkLifecycle::kResident, ChunkLifecycle::kEvictable},
      Edge{ChunkLifecycle::kDirty, ChunkLifecycle::kMeshing},
      Edge{ChunkLifecycle::kDirty, ChunkLifecycle::kSaving},
      Edge{ChunkLifecycle::kDirty, ChunkLifecycle::kEvictable},
      Edge{ChunkLifecycle::kMeshing, ChunkLifecycle::kReadyToUpload},
      Edge{ChunkLifecycle::kMeshing, ChunkLifecycle::kDirty},
      Edge{ChunkLifecycle::kMeshing, ChunkLifecycle::kEvictable},
      Edge{ChunkLifecycle::kReadyToUpload, ChunkLifecycle::kResident},
      Edge{ChunkLifecycle::kReadyToUpload, ChunkLifecycle::kDirty},
      Edge{ChunkLifecycle::kReadyToUpload, ChunkLifecycle::kSaving},
      Edge{ChunkLifecycle::kReadyToUpload, ChunkLifecycle::kEvictable},
      Edge{ChunkLifecycle::kSaving, ChunkLifecycle::kResident},
      Edge{ChunkLifecycle::kSaving, ChunkLifecycle::kDirty},
      Edge{ChunkLifecycle::kEvictable, ChunkLifecycle::kResident},
      Edge{ChunkLifecycle::kEvictable, ChunkLifecycle::kAbsent},
  };

  for (const auto from : kStates) {
    for (const auto to : kStates) {
      bool expected = false;
      for (const auto& edge : legal) {
        if (edge.from == from && edge.to == to) expected = true;
      }
      CAPTURE(describe(from));
      CAPTURE(describe(to));
      CHECK(can_transition(from, to) == expected);
    }
  }
}

TEST_CASE("chunk lifecycle: self edges and invalid states are rejected") {
  for (const auto state : kStates) {
    CHECK_FALSE(can_transition(state, state));
  }
  CHECK_FALSE(can_transition(ChunkLifecycle::kCount_,
                             ChunkLifecycle::kResident));
  CHECK_FALSE(can_transition(ChunkLifecycle::kResident,
                             ChunkLifecycle::kCount_));
}

TEST_CASE("chunk lifecycle: transition mutates only across a legal edge") {
  auto state = ChunkLifecycle::kAbsent;
  CHECK(transition(state, ChunkLifecycle::kResident) == false);
  CHECK(state == ChunkLifecycle::kAbsent);

  REQUIRE(transition(state, ChunkLifecycle::kRequested));
  REQUIRE(transition(state, ChunkLifecycle::kGenerating));
  REQUIRE(transition(state, ChunkLifecycle::kResident));
  REQUIRE(transition(state, ChunkLifecycle::kDirty));
  REQUIRE(transition(state, ChunkLifecycle::kMeshing));
  REQUIRE(transition(state, ChunkLifecycle::kReadyToUpload));
  REQUIRE(transition(state, ChunkLifecycle::kSaving));
  REQUIRE(transition(state, ChunkLifecycle::kResident));
  REQUIRE(transition(state, ChunkLifecycle::kEvictable));
  REQUIRE(transition(state, ChunkLifecycle::kAbsent));
  CHECK(state == ChunkLifecycle::kAbsent);
}

TEST_CASE("chunk lifecycle: every state is reachable and can return to absent") {
  // A tiny BFS over the public edge table, rather than a second hand-written
  // path: a typo that strands a state fails this test even if its edge was
  // accidentally included in the exact-edge case above too.
  const auto reachable_from = [](ChunkLifecycle start) {
    std::array<bool, kStates.size()> seen{};
    std::array<ChunkLifecycle, kStates.size()> queue{};
    std::size_t first = 0;
    std::size_t last = 1;
    queue[0] = start;
    seen[index_of(start)] = true;
    while (first < last) {
      const auto from = queue[first++];
      for (const auto to : kStates) {
        if (!seen[index_of(to)] && can_transition(from, to)) {
          seen[index_of(to)] = true;
          queue[last++] = to;
        }
      }
    }
    return seen;
  };

  const auto from_absent = reachable_from(ChunkLifecycle::kAbsent);
  for (const auto state : kStates) {
    CAPTURE(describe(state));
    CHECK(from_absent[index_of(state)]);
    CHECK(reachable_from(state)[index_of(ChunkLifecycle::kAbsent)]);
  }
}

TEST_CASE("chunk lifecycle: payload and in-flight predicates partition the states") {
  for (const auto state : kStates) {
    const bool expected_cells = state != ChunkLifecycle::kAbsent &&
                                state != ChunkLifecycle::kRequested;
    CHECK(has_cells(state) == expected_cells);
    CHECK(is_in_flight(state) ==
          (state == ChunkLifecycle::kRequested ||
           state == ChunkLifecycle::kGenerating ||
           state == ChunkLifecycle::kMeshing ||
           state == ChunkLifecycle::kSaving));
  }
}
