// No DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN here - test_coords.cpp owns
// doctest's main for the ws::world suite.
#include <doctest/doctest.h>

#include <cstdint>
#include <type_traits>

#include <ws/world/chunk_state.hpp>

// The header promises a store hands these out by value freely; pin that.
static_assert(std::is_trivially_copyable_v<ws::world::ChunkState>);

TEST_CASE("chunk state: a new chunk owes nothing and has not moved") {
  const ws::world::ChunkState state;
  CHECK(state.revision == 0u);
  CHECK_FALSE(state.any_dirty());
  CHECK_FALSE(state.is_dirty(ws::world::DirtyFlag::kMesh));
  CHECK_FALSE(state.is_dirty(ws::world::DirtyFlag::kSave));
  CHECK_FALSE(state.is_dirty(ws::world::DirtyFlag::kLight));
  CHECK(state.lifecycle == ws::world::ChunkLifecycle::kAbsent);
}

TEST_CASE("chunk state: the first mark of a flag is the one that moves the revision") {
  ws::world::ChunkState state;
  state.mark_dirty(ws::world::DirtyFlag::kMesh);
  CHECK(state.revision == 1u);
  CHECK(state.is_dirty(ws::world::DirtyFlag::kMesh));

  // A second mark of the SAME flag owes nothing new and must not move.
  state.mark_dirty(ws::world::DirtyFlag::kMesh);
  CHECK(state.revision == 1u);

  // A different flag is new work, so it does move.
  state.mark_dirty(ws::world::DirtyFlag::kSave);
  CHECK(state.revision == 2u);
}

TEST_CASE("chunk state: a combined mark bumps once, not once per flag") {
  ws::world::ChunkState state;
  state.mark_dirty(ws::world::DirtyFlag::kMesh |
                  ws::world::DirtyFlag::kLight);
  CHECK(state.revision == 1u);
  CHECK(state.is_dirty(ws::world::DirtyFlag::kMesh));
  CHECK(state.is_dirty(ws::world::DirtyFlag::kLight));

  // Re-marking the pair a second time is still a no-op.
  state.mark_dirty(ws::world::DirtyFlag::kMesh |
                  ws::world::DirtyFlag::kLight);
  CHECK(state.revision == 1u);

  // Extending the pair by the one missing flag is a single new flag.
  state.mark_dirty(ws::world::DirtyFlag::kMesh |
                  ws::world::DirtyFlag::kLight |
                  ws::world::DirtyFlag::kSave);
  CHECK(state.revision == 2u);
}

TEST_CASE("chunk state: clearing is not a content change") {
  ws::world::ChunkState state;
  state.mark_dirty(ws::world::DirtyFlag::kMesh);
  state.mark_dirty(ws::world::DirtyFlag::kSave);
  const std::uint64_t before = state.revision;

  state.clear_dirty(ws::world::DirtyFlag::kMesh);
  CHECK(state.revision == before);
  CHECK_FALSE(state.is_dirty(ws::world::DirtyFlag::kMesh));
  CHECK(state.is_dirty(ws::world::DirtyFlag::kSave));
  CHECK(state.any_dirty());

  state.clear_dirty(ws::world::DirtyFlag::kSave);
  CHECK(state.revision == before);
  CHECK_FALSE(state.any_dirty());

  // After a clear the flag is dirty again by the next edit, so that edit
  // moves the revision again.
  state.mark_dirty(ws::world::DirtyFlag::kMesh);
  CHECK(state.revision == before + 1u);
}

TEST_CASE("chunk state: marking kNone owes nothing") {
  ws::world::ChunkState state;
  state.mark_dirty(ws::world::DirtyFlag::kNone);
  CHECK(state.revision == 0u);
  CHECK_FALSE(state.any_dirty());
}

TEST_CASE("chunk state: a content change that owes no pass still moves the revision") {
  ws::world::ChunkState state;
  state.mark_dirty(ws::world::DirtyFlag::kMesh);
  state.bump_revision();
  state.bump_revision();
  CHECK(state.revision == 3u);
  CHECK(state.is_dirty(ws::world::DirtyFlag::kMesh));
}

TEST_CASE("chunk state: a job can decide its result is stale on revision alone") {
  ws::world::ChunkState state;
  state.mark_dirty(ws::world::DirtyFlag::kMesh);
  const auto job_started_at = state.revision;

  // The edit the mesher is now working on; a second one lands while it runs.
  state.mark_dirty(ws::world::DirtyFlag::kLight);
  CHECK(state.revision != job_started_at);

  // ... and a third edit before the pass runs is invisible to the counter,
  // which is correct: the mesher owes one rebuild either way.
  state.mark_dirty(ws::world::DirtyFlag::kLight);
  CHECK(state.revision == 2u);
  CHECK(state.revision != job_started_at);
}