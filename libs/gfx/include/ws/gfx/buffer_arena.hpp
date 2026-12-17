#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

#include <ws/core/result.hpp>
#include <ws/gfx/gpu.hpp>

namespace ws::gfx {

// One immutable payload, written through a reusable host staging slot into a
// suballocated device-local buffer. The returned handles contain no VMA type.
struct BufferAllocation {
    std::uint64_t id = 0;
    std::uint64_t buffer = 0;
    std::uint64_t offset = 0;
    std::uint64_t size = 0;
};

struct BufferArenaDesc {
    std::uint64_t block_size = 16u * 1024u * 1024u;
    std::uint64_t staging_capacity = 1024u * 1024u;
    std::uint32_t staging_slots = 4;
    std::uint64_t alignment = 256;
};

struct BufferRelocation {
    std::uint64_t id = 0;
    BufferAllocation allocation{};
};

struct BufferArenaStats {
    std::uint64_t blocks = 0;
    std::uint64_t capacity_bytes = 0;
    std::uint64_t used_bytes = 0;
    std::uint64_t uploads = 0;
    std::uint64_t pending_uploads = 0;
    std::uint64_t compactions = 0;
};

// Mesh storage shared by many small allocations. Calls are owner-thread only.
// write() submits on the Gpu's render queue: later draws on that queue need no
// CPU wait. release() is safe only after the owner's frames-in-flight retirement.
// shutdown() requires the device to be idle, like the renderer that owns it.
class BufferArena {
public:
    BufferArena();
    ~BufferArena();
    BufferArena(const BufferArena&) = delete;
    BufferArena& operator=(const BufferArena&) = delete;

    core::Status init(const Gpu& gpu, const BufferArenaDesc& desc = {});
    void shutdown();

    core::Status write(const void* const* parts, const std::uint64_t* sizes,
                       std::size_t part_count, BufferAllocation& out);
    [[nodiscard]] bool release(std::uint64_t id);
    // Destroys a buffer previously returned by compact(), after the caller's
    // recorded-frame grace period. Unknown/live buffer handles are untouched.
    [[nodiscard]] bool reclaim_retired_buffer(std::uint64_t buffer);
    [[nodiscard]] BufferAllocation find(std::uint64_t id) const;

    // Relocates live allocations into fresh storage; never overwrites a range
    // that a recorded frame could still read. On success the caller updates its
    // mesh offsets from relocated and defers destruction of retired_buffers.
    // On failure both outputs are empty and all original allocations stay live.
    core::Status compact(std::vector<BufferRelocation>& relocated,
                         std::vector<std::uint64_t>& retired_buffers);
    [[nodiscard]] BufferArenaStats stats() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace ws::gfx
