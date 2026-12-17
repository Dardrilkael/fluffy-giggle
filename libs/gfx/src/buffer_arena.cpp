#include <ws/gfx/buffer_arena.hpp>

#include <volk.h>

#include <algorithm>
#include <cstring>
#include <limits>
#include <map>
#include <utility>

#include "buffer_suballocator.h"

namespace ws::gfx {
namespace {

constexpr std::int32_t kErrOrder = 1;
constexpr std::int32_t kErrArenaInvalid = 504;
constexpr std::int32_t kErrArenaPool = 505;
constexpr std::int32_t kErrArenaStaging = 506;
constexpr std::int32_t kErrArenaSubmit = 507;
constexpr std::uint32_t kMeshBufferUsage =
    VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT |
    VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT;

struct LiveAllocation {
    BufferAllocation value{};
    std::uint64_t reserved = 0;
};

struct Block {
    BufferOut storage{};
    std::unique_ptr<BufferSuballocator> ranges;
    std::map<std::uint64_t, LiveAllocation> live;
};

struct StagingSlot {
    BufferOut storage{};
    std::uint64_t capacity = 0;
    VkCommandBuffer command = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    bool pending = false;
};

struct Copy {
    std::uint64_t source = 0;
    std::uint64_t destination = 0;
    std::uint64_t source_offset = 0;
    std::uint64_t destination_offset = 0;
    std::uint64_t size = 0;
};

}  // namespace

struct BufferArena::Impl {
    const Gpu* gpu = nullptr;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    VkCommandPool pool = VK_NULL_HANDLE;
    BufferArenaDesc desc{};
    std::vector<std::unique_ptr<Block>> blocks;
    std::vector<std::unique_ptr<Block>> retired;
    std::vector<StagingSlot> slots;
    std::map<std::uint64_t, Block*> owners;
    std::uint64_t next_id = 1;
    std::size_t next_slot = 0;
    std::uint64_t uploads = 0;
    std::uint64_t compactions = 0;

    core::Status create_block(std::uint64_t minimum,
                              std::unique_ptr<Block>& out) {
        const std::uint64_t capacity = std::max(desc.block_size, minimum);
        if (capacity == 0 || capacity > std::numeric_limits<VkDeviceSize>::max() ||
            align_buffer_offset(capacity, desc.alignment) < capacity) {
            return core::fail(kErrArenaInvalid, "gfx",
                              "buffer arena block size is not representable");
        }
        auto block = std::make_unique<Block>();
        BufferOut storage{};
        const core::Status created = gpu->create_buffer(
            {capacity, kMeshBufferUsage, BufferMemoryProfile::device_local},
            storage);
        if (!created) return created;
        block->storage = storage;
        block->ranges = std::make_unique<BufferSuballocator>(capacity,
                                                              desc.alignment);
        out = std::move(block);
        return {};
    }

    core::Status create_slot(StagingSlot& slot, std::uint64_t capacity) {
        BufferOut storage{};
        const core::Status created = gpu->create_buffer(
            {capacity, VK_BUFFER_USAGE_TRANSFER_SRC_BIT}, storage);
        if (!created) return created;
        slot.storage = storage;
        slot.capacity = capacity;
        if (slot.command == VK_NULL_HANDLE) {
            VkCommandBufferAllocateInfo allocate{};
            allocate.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
            allocate.commandPool = pool;
            allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
            allocate.commandBufferCount = 1;
            if (vkAllocateCommandBuffers(device, &allocate, &slot.command) !=
                VK_SUCCESS) {
                return core::fail(kErrArenaStaging, "gfx",
                                  "buffer arena command allocation failed");
            }
        }
        if (slot.fence == VK_NULL_HANDLE) {
            VkFenceCreateInfo fence{};
            fence.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
            fence.flags = VK_FENCE_CREATE_SIGNALED_BIT;
            if (vkCreateFence(device, &fence, nullptr, &slot.fence) != VK_SUCCESS) {
                return core::fail(kErrArenaStaging, "gfx",
                                  "buffer arena fence creation failed");
            }
        }
        return {};
    }

    core::Status acquire_slot(std::uint64_t payload, StagingSlot*& out) {
        out = nullptr;
        for (std::size_t n = 0; n < slots.size(); ++n) {
            StagingSlot& slot = slots[(next_slot + n) % slots.size()];
            if (slot.pending) {
                const VkResult status = vkGetFenceStatus(device, slot.fence);
                if (status == VK_NOT_READY) continue;
                if (status != VK_SUCCESS) {
                    return core::fail(kErrArenaSubmit, "gfx",
                                      "buffer arena staging fence query failed");
                }
            }
            slot.pending = false;
            out = &slot;
            next_slot = (next_slot + n + 1) % slots.size();
            break;
        }
        if (out == nullptr) {
            StagingSlot& slot = slots[next_slot];
            const VkResult waited = vkWaitForFences(device, 1, &slot.fence,
                                                    VK_TRUE, UINT64_MAX);
            if (waited != VK_SUCCESS) {
                return core::fail(kErrArenaSubmit, "gfx",
                                  "buffer arena staging fence wait failed");
            }
            slot.pending = false;
            out = &slot;
            next_slot = (next_slot + 1) % slots.size();
        }
        if (out->capacity < payload) {
            gpu->destroy_buffer(out->storage.buffer, out->storage.allocation);
            out->storage = {};
            out->capacity = 0;
            const core::Status grown = create_slot(*out, payload);
            if (!grown) return grown;
        }
        return {};
    }

    core::Status submit(StagingSlot& slot, const std::vector<Copy>& copies,
                        std::uint64_t compacted_source = 0) {
        vkResetCommandBuffer(slot.command, 0);
        vkResetFences(device, 1, &slot.fence);
        VkCommandBufferBeginInfo begin{};
        begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        if (vkBeginCommandBuffer(slot.command, &begin) != VK_SUCCESS) {
            vkResetFences(device, 1, &slot.fence);
            return core::fail(kErrArenaSubmit, "gfx",
                              "buffer arena command begin failed");
        }
        if (compacted_source != 0) {
            // Queue order is not a memory dependency. Earlier upload writes
            // must be visible to this copy, and recorded vertex/index reads
            // must finish before the old block can leave the live set.
            VkBufferMemoryBarrier source{};
            source.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
            source.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT |
                                   VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT |
                                   VK_ACCESS_INDEX_READ_BIT;
            source.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            source.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            source.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            source.buffer = handle_from_u64<VkBuffer>(compacted_source);
            source.offset = 0;
            source.size = VK_WHOLE_SIZE;
            vkCmdPipelineBarrier(slot.command,
                                 VK_PIPELINE_STAGE_TRANSFER_BIT |
                                     VK_PIPELINE_STAGE_VERTEX_INPUT_BIT,
                                 VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                                 0, nullptr, 1, &source, 0, nullptr);
        }
        for (const Copy& item : copies) {
            const VkBufferCopy region{item.source_offset, item.destination_offset,
                                      item.size};
            vkCmdCopyBuffer(slot.command, handle_from_u64<VkBuffer>(item.source),
                            handle_from_u64<VkBuffer>(item.destination), 1, &region);
        }
        std::vector<VkBufferMemoryBarrier> barriers;
        barriers.reserve(copies.size());
        for (const Copy& item : copies) {
            VkBufferMemoryBarrier barrier{};
            barrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
            barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            barrier.dstAccessMask = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT |
                                    VK_ACCESS_INDEX_READ_BIT;
            barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.buffer = handle_from_u64<VkBuffer>(item.destination);
            barrier.offset = item.destination_offset;
            barrier.size = item.size;
            barriers.push_back(barrier);
        }
        vkCmdPipelineBarrier(slot.command, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_VERTEX_INPUT_BIT, 0, 0, nullptr,
                             static_cast<std::uint32_t>(barriers.size()),
                             barriers.data(), 0, nullptr);
        if (vkEndCommandBuffer(slot.command) != VK_SUCCESS) {
            vkResetFences(device, 1, &slot.fence);
            return core::fail(kErrArenaSubmit, "gfx",
                              "buffer arena command end failed");
        }
        VkSubmitInfo submit_info{};
        submit_info.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        submit_info.commandBufferCount = 1;
        submit_info.pCommandBuffers = &slot.command;
        if (vkQueueSubmit(queue, 1, &submit_info, slot.fence) != VK_SUCCESS) {
            vkResetFences(device, 1, &slot.fence);
            return core::fail(kErrArenaSubmit, "gfx",
                              "buffer arena queue submit failed");
        }
        slot.pending = true;
        return {};
    }

    void destroy_block(Block& block) {
        gpu->destroy_buffer(block.storage.buffer, block.storage.allocation);
        block.storage = {};
        block.live.clear();
    }

    void clear() {
        if (gpu == nullptr) return;
        for (StagingSlot& slot : slots) {
            if (slot.pending) {
                (void)vkWaitForFences(device, 1, &slot.fence, VK_TRUE, UINT64_MAX);
            }
            if (slot.fence != VK_NULL_HANDLE) vkDestroyFence(device, slot.fence, nullptr);
            gpu->destroy_buffer(slot.storage.buffer, slot.storage.allocation);
        }
        slots.clear();
        for (auto& block : blocks) destroy_block(*block);
        for (auto& block : retired) destroy_block(*block);
        blocks.clear();
        retired.clear();
        owners.clear();
        if (pool != VK_NULL_HANDLE) vkDestroyCommandPool(device, pool, nullptr);
        pool = VK_NULL_HANDLE;
        device = VK_NULL_HANDLE;
        queue = VK_NULL_HANDLE;
        gpu = nullptr;
    }
};

BufferArena::BufferArena() : impl_(std::make_unique<Impl>()) {}
BufferArena::~BufferArena() { shutdown(); }

core::Status BufferArena::init(const Gpu& gpu, const BufferArenaDesc& desc) {
    if (impl_->gpu != nullptr || gpu.device() == nullptr || gpu.queue() == nullptr) {
        return core::fail(kErrOrder, "gfx", "buffer arena requires a live, idle device");
    }
    if (desc.block_size == 0 || desc.staging_capacity == 0 ||
        desc.staging_slots == 0 || desc.alignment == 0 ||
        (desc.alignment & (desc.alignment - 1)) != 0) {
        return core::fail(kErrArenaInvalid, "gfx", "invalid buffer arena descriptor");
    }
    impl_->gpu = &gpu;
    impl_->device = static_cast<VkDevice>(gpu.device());
    impl_->queue = static_cast<VkQueue>(gpu.queue());
    impl_->desc = desc;
    VkCommandPoolCreateInfo pool{};
    pool.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    pool.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pool.queueFamilyIndex = gpu.queue_family();
    if (vkCreateCommandPool(impl_->device, &pool, nullptr, &impl_->pool) != VK_SUCCESS) {
        impl_->clear();
        return core::fail(kErrArenaPool, "gfx", "buffer arena command pool failed");
    }
    impl_->slots.resize(desc.staging_slots);
    for (StagingSlot& slot : impl_->slots) {
        const core::Status created = impl_->create_slot(slot, desc.staging_capacity);
        if (!created) {
            impl_->clear();
            return created;
        }
    }
    return {};
}

void BufferArena::shutdown() { impl_->clear(); }

core::Status BufferArena::write(const void* const* parts, const std::uint64_t* sizes,
                                std::size_t part_count, BufferAllocation& out) {
    out = {};
    if (parts == nullptr || sizes == nullptr || part_count == 0) {
        return core::fail(kErrArenaInvalid, "gfx", "buffer arena write has no payload");
    }
    std::uint64_t payload = 0;
    for (std::size_t i = 0; i < part_count; ++i) {
        if (sizes[i] == 0 || parts[i] == nullptr ||
            sizes[i] > std::numeric_limits<std::size_t>::max() ||
            sizes[i] > std::numeric_limits<std::uint64_t>::max() - payload) {
            return core::fail(kErrArenaInvalid, "gfx", "invalid buffer arena payload");
        }
        payload += sizes[i];
    }
    if (impl_->gpu == nullptr) {
        return core::fail(kErrOrder, "gfx", "buffer arena write before init");
    }
    const std::uint64_t reserved =
        align_buffer_offset(payload, impl_->desc.alignment);
    if (reserved < payload) {
        return core::fail(kErrArenaInvalid, "gfx",
                          "buffer arena payload alignment overflow");
    }
    Block* block = nullptr;
    BufferRange range{};
    for (auto& candidate : impl_->blocks) {
        if (candidate->ranges->allocate(payload, range)) {
            block = candidate.get();
            break;
        }
    }
    if (block == nullptr) {
        std::unique_ptr<Block> created;
        const core::Status status = impl_->create_block(reserved, created);
        if (!status) return status;
        block = created.get();
        impl_->blocks.push_back(std::move(created));
        if (!block->ranges->allocate(payload, range)) {
            return core::fail(kErrArenaInvalid, "gfx", "buffer arena range allocation failed");
        }
    }
    StagingSlot* slot = nullptr;
    core::Status status = impl_->acquire_slot(payload, slot);
    if (status) {
        auto* bytes = static_cast<unsigned char*>(slot->storage.mapped);
        std::vector<Copy> copies;
        copies.reserve(part_count);
        std::uint64_t source_offset = 0;
        std::uint64_t destination_offset = range.offset;
        for (std::size_t i = 0; i < part_count; ++i) {
            std::memcpy(bytes + source_offset, parts[i],
                        static_cast<std::size_t>(sizes[i]));
            copies.push_back({slot->storage.buffer, block->storage.buffer,
                              source_offset, destination_offset, sizes[i]});
            source_offset += sizes[i];
            destination_offset += sizes[i];
        }
        impl_->gpu->flush_buffer(slot->storage.allocation, 0, payload);
        status = impl_->submit(*slot, copies);
    }
    if (!status) {
        block->ranges->release(range);
        return status;
    }
    const std::uint64_t id = impl_->next_id++;
    if (impl_->next_id == 0) impl_->next_id = 1;
    BufferAllocation allocation{id, block->storage.buffer, range.offset, payload};
    block->live.emplace(id, LiveAllocation{allocation, range.size});
    impl_->owners.emplace(id, block);
    ++impl_->uploads;
    out = allocation;
    return {};
}

bool BufferArena::release(std::uint64_t id) {
    const auto found = impl_->owners.find(id);
    if (found == impl_->owners.end()) return false;
    Block* block = found->second;
    const auto live = block->live.find(id);
    if (live == block->live.end()) return false;
    block->ranges->release({live->second.value.offset, live->second.reserved});
    block->live.erase(live);
    impl_->owners.erase(found);
    return true;
}

bool BufferArena::reclaim_retired_buffer(std::uint64_t buffer) {
    const auto found = std::find_if(
        impl_->retired.begin(), impl_->retired.end(),
        [buffer](const std::unique_ptr<Block>& block) {
            return block->storage.buffer == buffer;
        });
    if (found == impl_->retired.end()) return false;
    impl_->destroy_block(**found);
    impl_->retired.erase(found);
    return true;
}

BufferAllocation BufferArena::find(std::uint64_t id) const {
    const auto found = impl_->owners.find(id);
    if (found == impl_->owners.end()) return {};
    const auto live = found->second->live.find(id);
    return live == found->second->live.end() ? BufferAllocation{} : live->second.value;
}

core::Status BufferArena::compact(std::vector<BufferRelocation>& relocated,
                                  std::vector<std::uint64_t>& retired_buffers) {
    relocated.clear();
    retired_buffers.clear();
    if (impl_->gpu == nullptr) {
        return core::fail(kErrOrder, "gfx", "buffer arena compaction before init");
    }
    auto selected = impl_->blocks.end();
    std::uint64_t most_fragmented = 0;
    for (auto it = impl_->blocks.begin(); it != impl_->blocks.end(); ++it) {
        Block& block = **it;
        std::uint64_t used_end = 0;
        std::uint64_t used = 0;
        std::vector<BufferRange> live;
        for (const auto& [id, allocation] : block.live) {
            (void)id;
            if (allocation.reserved >
                std::numeric_limits<std::uint64_t>::max() - used) {
                return core::fail(kErrArenaInvalid, "gfx",
                                  "buffer arena compaction size overflow");
            }
            used_end = std::max(used_end, allocation.value.offset + allocation.reserved);
            used += allocation.reserved;
            live.push_back({allocation.value.offset, allocation.reserved});
        }
        if (block.live.empty() && impl_->blocks.size() > 1) {
            selected = it;
            most_fragmented = block.ranges->capacity();
            break;
        }
        const std::uint64_t fragmented = block.ranges->fragmented_bytes(used_end);
        // A free tail is growth capacity in the only block, but reclaimable
        // storage once another block exists. Include it in that case or a
        // half-empty block whose last allocation was released never compacts.
        const std::uint64_t reclaimable =
            fragmented + (impl_->blocks.size() > 1
                              ? block.ranges->capacity() - used_end
                              : 0);
        if (!block.live.empty() && used > 0 &&
            reclaimable >= block.ranges->capacity() / 2 &&
            reclaimable > most_fragmented) {
            selected = it;
            most_fragmented = reclaimable;
        }
    }
    if (selected == impl_->blocks.end()) return {};
    Block& old = **selected;
    if (old.live.empty()) {
        retired_buffers.push_back(old.storage.buffer);
        impl_->retired.push_back(std::move(*selected));
        impl_->blocks.erase(selected);
        ++impl_->compactions;
        return {};
    }

    std::vector<BufferRange> live;
    live.reserve(old.live.size());
    for (const auto& [id, allocation] : old.live) {
        (void)id;
        live.push_back({allocation.value.offset, allocation.reserved});
    }
    std::vector<BufferMove> moves;
    if (!BufferSuballocator::try_compaction_plan(live, impl_->desc.alignment,
                                                 moves)) {
        return core::fail(kErrArenaInvalid, "gfx",
                          "buffer arena compaction plan overflow");
    }
    const std::uint64_t needed = moves.empty() ? 0 : moves.back().to + moves.back().size;
    std::unique_ptr<Block> replacement;
    const BufferArenaDesc saved = impl_->desc;
    impl_->desc.block_size = std::max(saved.block_size / 4, needed);
    const core::Status created = impl_->create_block(needed, replacement);
    impl_->desc = saved;
    if (!created) return created;

    std::map<std::uint64_t, BufferRange> destinations;
    std::vector<Copy> copies;
    for (const auto& [id, allocation] : old.live) {
        BufferRange destination{};
        if (!replacement->ranges->allocate(allocation.value.size, destination)) {
            impl_->destroy_block(*replacement);
            return core::fail(kErrArenaInvalid, "gfx", "buffer arena compaction plan overflow");
        }
        destinations.emplace(id, destination);
        copies.push_back({old.storage.buffer, replacement->storage.buffer,
                          allocation.value.offset, destination.offset,
                          allocation.value.size});
    }
    StagingSlot* slot = nullptr;
    core::Status status = impl_->acquire_slot(0, slot);
    if (status) status = impl_->submit(*slot, copies, old.storage.buffer);
    if (!status) {
        impl_->destroy_block(*replacement);
        return status;
    }

    for (const auto& [id, allocation] : old.live) {
        const BufferRange destination = destinations.at(id);
        BufferAllocation value{id, replacement->storage.buffer, destination.offset,
                               allocation.value.size};
        replacement->live.emplace(id, LiveAllocation{value, destination.size});
        impl_->owners[id] = replacement.get();
        relocated.push_back({id, value});
    }
    retired_buffers.push_back(old.storage.buffer);
    impl_->retired.push_back(std::move(*selected));
    impl_->blocks.erase(selected);
    impl_->blocks.push_back(std::move(replacement));
    ++impl_->compactions;
    return {};
}

BufferArenaStats BufferArena::stats() const {
    BufferArenaStats out;
    out.blocks = impl_->blocks.size();
    out.uploads = impl_->uploads;
    out.compactions = impl_->compactions;
    for (const auto& block : impl_->blocks) {
        out.capacity_bytes += block->ranges->capacity();
        for (const auto& [id, allocation] : block->live) {
            (void)id;
            out.used_bytes += allocation.value.size;
        }
    }
    for (const StagingSlot& slot : impl_->slots) {
        if (slot.pending) ++out.pending_uploads;
    }
    return out;
}

}  // namespace ws::gfx
