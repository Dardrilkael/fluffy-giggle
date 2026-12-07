#pragma once

// ws::world - a sparse directory of loaded chunks.
//
// What this replaces: a fixed-dimension volume whose every chunk existed
// from construction and was addressed by array index. That shape cannot
// stream - the player walking west of x=0 has left the world, and "the
// world is 256 wide" is a wall no caller can knock down without a
// rewrite. It also cannot give memory back.
//
// This directory inverts it. The world IS the set of loaded chunks; the
// set grows and shrinks at runtime; and an address means the same chunk
// wherever the player is - including at negative coordinates, which is
// what the floor-division mapping in coords.hpp exists for.
//
// Storage stays dense INSIDE a chunk (the caller owns that) and sparse
// BETWEEN chunks. The template parameter is whatever one loaded chunk
// holds; the directory neither knows nor cares what the cells are.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <type_traits>
#include <utility>

#include "coords.hpp"

namespace ws::world {

// Order over chunk addresses for the directory's map: z-major, row by
// row, which is the order the old fixed chunk-major volume walked. A
// caller iterating the loaded set therefore sees chunks in the same
// sequence it did before the switch.
//
// An ordered map rather than a hash map, deliberately: iteration order
// is then deterministic for free. The voxel renderer and the CPU mesher
// both walk the loaded set, and what they emit in order feeds GPU frame
// comparisons - a hash map's unspecified order would let the same build
// draw a different order run to run. Lookups stay one O(log n) probe over
// a few hundred keys, and nothing here is a per-cell hot loop.
struct ChunkAddressLess {
  [[nodiscard]] constexpr bool operator()(
      const ChunkCoord& left, const ChunkCoord& right) const noexcept {
    return left.z != right.z ? left.z < right.z : left.x < right.x;
  }
};

template <class ChunkT>
class ChunkDirectory {
 public:
  using Address = ChunkCoord;
  using Chunk = ChunkT;

  static_assert(std::is_constructible_v<Chunk, Address>,
                "a chunk must be constructible from its ChunkCoord");

  // The loaded chunks' bounding address box, in chunk units, inclusive.
  // An empty directory answers the default (min > max), so a consumer
  // never needs a separate "is anything loaded" branch before using it.
  struct Box {
    std::int32_t min_x = 0;
    std::int32_t min_z = 0;
    std::int32_t max_x = -1;
    std::int32_t max_z = -1;

    [[nodiscard]] constexpr bool empty() const noexcept {
      return min_x > max_x || min_z > max_z;
    }
  };

  // Loads the chunk at `address`, constructing it from that address when
  // it is not loaded yet, and returns it either way.
  //
  // The reference is stable for the life of the directory: map nodes do
  // not move when more chunks load, so a caller may hold one across
  // further growth - that is what makes a generator able to write through
  // a chunk it grabbed earlier while the directory keeps filling.
  [[nodiscard]] Chunk& load(Address address) {
    return chunks_.try_emplace(address, address).first->second;
  }

  // The chunk at `address`, or nullptr when it is not loaded.
  //
  // A read must never create: an unloaded chunk is indistinguishable from
  // an empty one to a reader, and materializing on lookup would turn
  // every probe into a mutation (and a leak, since nothing would ever
  // free the chunk a stray probe conjured).
  [[nodiscard]] Chunk* find(Address address) noexcept {
    const auto it = chunks_.find(address);
    return it != chunks_.end() ? &it->second : nullptr;
  }
  [[nodiscard]] const Chunk* find(Address address) const noexcept {
    const auto it = chunks_.find(address);
    return it != chunks_.end() ? &it->second : nullptr;
  }

  // Drops the chunk; false when it was not loaded. The dropped copy is
  // destroyed here, which is the whole point: unloading is how a
  // streaming world hands memory back.
  bool unload(Address address) noexcept {
    return chunks_.erase(address) != 0u;
  }

  void clear() noexcept { chunks_.clear(); }

  [[nodiscard]] std::size_t size() const noexcept { return chunks_.size(); }
  [[nodiscard]] bool empty() const noexcept { return chunks_.empty(); }

  // Every loaded chunk, in address order. `visit` takes a Chunk& (or a
  // const Chunk&, on the const overload).
  template <class Fn>
  void for_each(Fn&& visit) {
    for (auto& entry : chunks_) visit(entry.second);
  }
  template <class Fn>
  void for_each(Fn&& visit) const {
    for (const auto& entry : chunks_) visit(entry.second);
  }

  // The bounding box of the loaded set, in chunk units. Walks the
  // directory, so it is O(n): call it per frame at most, never per cell.
  [[nodiscard]] Box bounds() const noexcept {
    Box box{};
    bool first = true;
    for (const auto& entry : chunks_) {
      const Address& address = entry.first;
      if (first) {
        box.min_x = address.x;
        box.max_x = address.x;
        box.min_z = address.z;
        box.max_z = address.z;
        first = false;
        continue;
      }
      box.min_x = std::min(box.min_x, address.x);
      box.max_x = std::max(box.max_x, address.x);
      box.min_z = std::min(box.min_z, address.z);
      box.max_z = std::max(box.max_z, address.z);
    }
    return box;
  }

 private:
  std::map<Address, Chunk, ChunkAddressLess> chunks_;
};

}  // namespace ws::world