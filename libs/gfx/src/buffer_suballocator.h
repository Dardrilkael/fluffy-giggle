#pragma once

#include <algorithm>
#include <cstdint>
#include <limits>
#include <vector>

namespace ws::gfx {

struct BufferRange {
    std::uint64_t offset = 0;
    std::uint64_t size = 0;
};

struct BufferMove {
    std::uint64_t from = 0;
    std::uint64_t to = 0;
    std::uint64_t size = 0;
};

[[nodiscard]] constexpr std::uint64_t align_buffer_offset(
    std::uint64_t value, std::uint64_t alignment) {
    if (alignment == 0) return value;
    const std::uint64_t padding =
        (alignment - value % alignment) % alignment;
    return padding > std::numeric_limits<std::uint64_t>::max() - value
               ? std::numeric_limits<std::uint64_t>::max()
               : value + padding;
}

// First-fit ranges with deterministic order and immediate adjacent coalescing.
// Reserved size includes alignment padding; payload size stays with the handle.
class BufferSuballocator {
public:
    BufferSuballocator() = default;
    explicit BufferSuballocator(std::uint64_t capacity,
                                std::uint64_t alignment = 256)
        : capacity_(capacity), alignment_(alignment), free_{{0, capacity}} {}

    [[nodiscard]] bool allocate(std::uint64_t size, BufferRange& out) {
        out = {};
        if (size == 0 || alignment_ == 0) return false;
        if (size > std::numeric_limits<std::uint64_t>::max() -
                       (alignment_ - 1)) {
            return false;
        }
        const std::uint64_t reserved = align_buffer_offset(size, alignment_);
        for (auto it = free_.begin(); it != free_.end(); ++it) {
            if (it->size < reserved) continue;
            out = {it->offset, reserved};
            it->offset += reserved;
            it->size -= reserved;
            if (it->size == 0) free_.erase(it);
            return true;
        }
        return false;
    }

    void release(BufferRange range) {
        if (range.size == 0 || range.offset >= capacity_ ||
            range.size > capacity_ - range.offset) return;
        auto next = std::lower_bound(
            free_.begin(), free_.end(), range.offset,
            [](const BufferRange& item, std::uint64_t offset) {
                return item.offset < offset;
            });
        next = free_.insert(next, range);
        if (next != free_.begin()) {
            auto previous = std::prev(next);
            if (previous->offset + previous->size == next->offset) {
                previous->size += next->size;
                next = free_.erase(next);
                next = previous;
            }
        }
        auto following = std::next(next);
        if (following != free_.end() &&
            next->offset + next->size == following->offset) {
            next->size += following->size;
            free_.erase(following);
        }
    }

    // Fragmented bytes exclude the unused tail: that tail is growth capacity,
    // not a reason to compact the same block repeatedly.
    [[nodiscard]] std::uint64_t fragmented_bytes(std::uint64_t used_end) const {
        std::uint64_t total = 0;
        for (const BufferRange& range : free_) {
            if (range.offset < used_end) {
                total += std::min(range.size, used_end - range.offset);
            }
        }
        return total;
    }

    [[nodiscard]] static bool try_compaction_plan(
        const std::vector<BufferRange>& live, std::uint64_t alignment,
        std::vector<BufferMove>& moves) {
        moves.clear();
        if (alignment == 0) return false;
        std::vector<BufferRange> ordered = live;
        std::sort(ordered.begin(), ordered.end(),
                  [](const BufferRange& a, const BufferRange& b) {
                      return a.offset < b.offset;
                  });
        moves.reserve(ordered.size());
        std::uint64_t destination = 0;
        for (const BufferRange& range : ordered) {
            const std::uint64_t aligned =
                align_buffer_offset(destination, alignment);
            if (aligned < destination || range.size >
                std::numeric_limits<std::uint64_t>::max() - aligned) {
                moves.clear();
                return false;
            }
            moves.push_back({range.offset, aligned, range.size});
            destination = aligned + range.size;
        }
        return true;
    }

    [[nodiscard]] static std::vector<BufferMove> compaction_plan(
        const std::vector<BufferRange>& live, std::uint64_t alignment) {
        std::vector<BufferMove> moves;
        (void)try_compaction_plan(live, alignment, moves);
        return moves;
    }

    [[nodiscard]] const std::vector<BufferRange>& free_ranges() const { return free_; }
    [[nodiscard]] std::uint64_t capacity() const { return capacity_; }

private:
    std::uint64_t capacity_ = 0;
    std::uint64_t alignment_ = 256;
    std::vector<BufferRange> free_;
};

}  // namespace ws::gfx
