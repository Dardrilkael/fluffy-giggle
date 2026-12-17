// The Vulkan device half of Renderer2D - the stage-2 split out of
// renderer2d.cpp: init/shutdown, the swapchain-facing pipeline
// lifecycle, the frame-slot arenas and descriptor tables, texture
// upload, and the flush that replays the batch inside the render pass.
// The CPU-facing half (command recording, sort/replay, the texture/
// atlas/font registries, the public free-function layer) stays in
// src/render/renderer2d.cpp. One class, two TUs: the seam is the class
// header itself (src/render/renderer2d.h), so this file adds no new
// interface - just the members the shell calls and grows.

#include "render/renderer2d.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "render/renderer3d_math.h"
#include "render/shader_provider.h"

#include <ws/core/log.hpp>

namespace ws::ui::r2d {

// The chunk VP rides push constants, so its size is load-bearing for the
// pipeline layout's push-constant range.
static_assert(sizeof(batch::Mat4) == 64, "push constant = exactly one Mat4");

namespace {

// The white texture is the registry's index 0: Texture{} and every failed
// load resolve to it.
constexpr std::uint32_t kWhiteIndex = 0;

// Select a supported shadow-map size once during renderer initialization.
// Invalid input preserves the 2048 default; devices with a lower limit use
// the largest supported size that fits their maxImageDimension2D.
std::uint32_t configured_shadow_map_size(std::uint32_t device_limit) {
    std::uint32_t requested = kDefaultShadowMapSize;
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable: 4996)
#endif
    if (const char* value = std::getenv("WS_SHADOW_MAP_RESOLUTION")) {
#if defined(_MSC_VER)
#pragma warning(pop)
#endif
        if (std::strcmp(value, "2048") == 0) requested = 2048;
        else if (std::strcmp(value, "1024") == 0) requested = 1024;
        else if (std::strcmp(value, "512") == 0) requested = 512;
        else if (std::strcmp(value, "256") == 0) requested = 256;
    }
    constexpr std::uint32_t supported[] = {2048, 1024, 512, 256};
    for (const std::uint32_t size : supported) {
        if (size <= requested && size <= device_limit) return size;
    }
    return std::min(kDefaultShadowMapSize, device_limit);
}

// The chunk's clip as a scissor rect: intersected with the frame extent
// (kFullClip means "everything"), edges rounded outward by a sub-pixel so
// a boundary pixel never falls outside the intended rect. A clip that
// empties against the extent reports a zero dimension - flush skips the
// chunk, nothing legitimate could have rendered anyway.
VkRect2D clip_scissor(const float (&clip)[4], float fb_width,
                      float fb_height) {
    const float left = std::clamp(clip[0], 0.0f, fb_width);
    const float top = std::clamp(clip[1], 0.0f, fb_height);
    const float right = std::clamp(clip[0] + clip[2], 0.0f, fb_width);
    const float bottom = std::clamp(clip[1] + clip[3], 0.0f, fb_height);
    // Empty after clamping: report a zero extent BEFORE the outward rounding
    // below, which would otherwise widen e.g. [10.5, 10.5) into a 1 px
    // sliver and leak draws through a "clip everything" scope.
    if (right <= left || bottom <= top) {
        return VkRect2D{};
    }
    VkRect2D rect{};
    rect.offset.x = static_cast<int32_t>(left);
    rect.offset.y = static_cast<int32_t>(top);
    rect.extent.width = static_cast<uint32_t>(std::ceil(right)) - rect.offset.x;
    rect.extent.height = static_cast<uint32_t>(std::ceil(bottom)) - rect.offset.y;
    return rect;
}

VkRect2D chunk_scissor(const batch::Chunk& chunk, float fb_width,
                       float fb_height) {
    return clip_scissor(chunk.clip, fb_width, fb_height);
}

}  // namespace

// --- Renderer2D: GPU lifecycle ----------------------------------------------

bool Renderer2D::init(VkDevice device, VkPhysicalDevice physical_device,
                      const gfx::Gpu& gpu, VkQueue queue,
                      uint32_t queue_family, VkRenderPass render_pass,
                      VkFormat format, const TextureTier& tier,
                      uint32_t sample_count) {
    device_ = device;
    physical_device_ = physical_device;
    gpu_ = &gpu;
    queue_ = queue;
    queue_family_ = queue_family;
    render_pass_ = render_pass;
    format_ = format;
    tier_ = tier;
    // Phase 4: the pass's sample count, carried to every pipeline's
    // rasterizationSamples below (1 = the classic single-sample pass,
    // the pre-Phase-4 shape verbatim).
    sample_count_ = sample_count;
    // The tier decides which id a vertex's tex_index carries (chunk-local
    // slot vs global registry id), so the batch must know before the first
    // frame records.
    batch_.use_global_texture_ids(tier_.bindless);

    // The chunk VP rides push constants. The spec guarantees at least 128
    // bytes, so this only fires on a broken driver - fail loudly, not with
    // a pipeline layout that cannot work.
    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(physical_device_, &properties);
    shadow_map_size_ = configured_shadow_map_size(
        properties.limits.maxImageDimension2D);
    ws::core::info("ui: r2d shadow map resolution={}x{}", shadow_map_size_,
                   shadow_map_size_);
    if (properties.limits.maxPushConstantsSize < sizeof(batch::Mat4)) {
        ws::core::error("ui: r2d init failed - push constant limit is {} bytes",
                        properties.limits.maxPushConstantsSize);
        return false;
    }

    // Timestamp queries are optional. A graphics queue can execute without
    // timestamp support (timestampValidBits == 0); keep rendering normally
    // rather than turning a profiler feature into a device requirement.
    timestamp_period_ns_ = properties.limits.timestampPeriod;
    timestamp_valid_bits_ = 0;
    uint32_t queue_family_count = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(
        physical_device_, &queue_family_count, nullptr);
    std::vector<VkQueueFamilyProperties> queue_families(queue_family_count);
    if (queue_family_count != 0) {
        vkGetPhysicalDeviceQueueFamilyProperties(
            physical_device_, &queue_family_count, queue_families.data());
    }
    if (queue_family_ < queue_family_count &&
        properties.limits.timestampComputeAndGraphics == VK_TRUE) {
        timestamp_valid_bits_ =
            queue_families[queue_family_].timestampValidBits;
    }
    if (timestamp_valid_bits_ != 0 && timestamp_period_ns_ > 0.0) {
        VkQueryPoolCreateInfo query_info{};
        query_info.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
        query_info.queryType = VK_QUERY_TYPE_TIMESTAMP;
        query_info.queryCount = 2u * kMaxFramesInFlight;
        if (vkCreateQueryPool(device_, &query_info, nullptr,
                              &gpu_timestamp_pool_) != VK_SUCCESS) {
            gpu_timestamp_pool_ = VK_NULL_HANDLE;
            timestamp_valid_bits_ = 0;
            ws::core::warn("ui: GPU timestamp query pool unavailable");
        } else {
            name_object(VK_OBJECT_TYPE_QUERY_POOL,
                        reinterpret_cast<std::uint64_t>(gpu_timestamp_pool_),
                        "r2d GPU frame timestamps");
        }
    } else {
        timestamp_valid_bits_ = 0;
    }
    gpu_timestamp_pending_.fill(false);
    gpu_timestamp_recording_.fill(false);
    gpu_frame_ms_ = 0.0f;
    gpu_frame_serial_ = 0;

    VkCommandPoolCreateInfo upload_pool_info{};
    upload_pool_info.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    upload_pool_info.queueFamilyIndex = queue_family_;
    if (vkCreateCommandPool(device_, &upload_pool_info, nullptr,
                            &upload_pool_) != VK_SUCCESS) {
        ws::core::error("ui: r2d init failed - vkCreateCommandPool");
        return false;
    }
    name_object(VK_OBJECT_TYPE_COMMAND_POOL,
                reinterpret_cast<std::uint64_t>(upload_pool_),
                "r2d upload command pool");
    VkFenceCreateInfo upload_fence_info{};
    upload_fence_info.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    if (vkCreateFence(device_, &upload_fence_info, nullptr, &upload_fence_) !=
        VK_SUCCESS) {
        ws::core::error("ui: r2d init failed - vkCreateFence");
        return false;
    }
    name_object(VK_OBJECT_TYPE_FENCE,
                reinterpret_cast<std::uint64_t>(upload_fence_),
                "r2d upload fence");

    VkSamplerCreateInfo sampler_info{};
    sampler_info.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    sampler_info.magFilter = VK_FILTER_LINEAR;
    sampler_info.minFilter = VK_FILTER_LINEAR;
    // upload_texture blits a full mip chain into every texture; LINEAR
    // here picks between pre-filtered levels by LOD, so a sprite drawn
    // smaller than its bitmap samples the matching mip instead of
    // shimmering base-level texels. maxLod must open past the chain: the
    // zero-init default clamps it to 0, which would pin every sample to
    // the base level and mute the whole chain.
    sampler_info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    sampler_info.maxLod = VK_LOD_CLAMP_NONE;
    sampler_info.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampler_info.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampler_info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    if (vkCreateSampler(device_, &sampler_info, nullptr, &sampler_) !=
        VK_SUCCESS) {
        ws::core::error("ui: r2d init failed - vkCreateSampler");
        return false;
    }
    name_object(VK_OBJECT_TYPE_SAMPLER,
                reinterpret_cast<std::uint64_t>(sampler_), "r2d sampler");

    // White first: every descriptor slot starts bound to it, and flat-color
    // draws and failed loads resolve to it.
    const std::uint8_t kWhitePixel[4] = {255, 255, 255, 255};
    Texture white{};
    if (!upload_texture(kWhitePixel, 1, 1, &white)) {
        ws::core::error("ui: r2d init failed - white texture upload");
        return false;
    }
    // The registry's pivot point - every fallback resolves here - so it is
    // the one texture worth picking out in a capture.
    name_object(VK_OBJECT_TYPE_IMAGE,
                reinterpret_cast<std::uint64_t>(textures_[kWhiteIndex].image),
                "r2d white texture");
    name_object(VK_OBJECT_TYPE_IMAGE_VIEW,
                reinterpret_cast<std::uint64_t>(textures_[kWhiteIndex].view),
                "r2d white texture view");

    // One binding, whose shape is the tier's:
    // - bindless: the GLOBAL texture table, kMaxBindlessTextures slots
    //   (comment-tied to batch.frag's WS_BINDLESS branch and
    //   batch::kMaxBindlessTextures), partially bound (the init-time
    //   full-white write covers every roundable index; the flag keeps
    //   unbound slots legal anyway), update-after-bind when the device
    //   has it (new ids land at load time instead of each slot's idle
    //   flush). Non-immutable samplers: 1024 immutable handles would buy
    //   nothing over that init-time write, and the sampler rides every
    //   per-id write the table gets.
    // - chunked: a chunk's whole sampler table, immutable-sampled. The
    //   array size is comment-tied to kMaxTexturesPerChunk and batch.frag.
    std::array<VkSampler, batch::kMaxTexturesPerChunk> immutable{};
    VkDescriptorSetLayoutBinding binding{};
    binding.binding = 0;
    binding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    binding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    VkDescriptorSetLayoutCreateInfo set_layout_info{};
    set_layout_info.sType =
        VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    set_layout_info.bindingCount = 1;
    set_layout_info.pBindings = &binding;
    VkDescriptorSetLayoutBindingFlagsCreateInfo binding_flags_info{};
    VkDescriptorBindingFlags binding_flags =
        VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT;
    if (tier_.bindless) {
        binding.descriptorCount = batch::kMaxBindlessTextures;
        if (tier_.update_after_bind) {
            binding_flags |= VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT;
            // Sets from this layout must come from update-after-bind pools.
            set_layout_info.flags =
                VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT;
        }
        binding_flags_info.sType =
            VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO;
        binding_flags_info.bindingCount = 1;
        binding_flags_info.pBindingFlags = &binding_flags;
        set_layout_info.pNext = &binding_flags_info;
    } else {
        immutable.fill(sampler_);
        binding.descriptorCount = batch::kMaxTexturesPerChunk;
        binding.pImmutableSamplers = immutable.data();
    }
    if (vkCreateDescriptorSetLayout(device_, &set_layout_info, nullptr,
                                    &set_layout_) != VK_SUCCESS) {
        ws::core::error("ui: r2d init failed - vkCreateDescriptorSetLayout");
        return false;
    }
    name_object(VK_OBJECT_TYPE_DESCRIPTOR_SET_LAYOUT,
                reinterpret_cast<std::uint64_t>(set_layout_),
                tier_.bindless ? "r2d bindless texture table layout"
                               : "r2d chunk texture table layout");

    VkPushConstantRange push_range{};
    push_range.stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
    push_range.size = static_cast<uint32_t>(sizeof(batch::Mat4));
    VkPipelineLayoutCreateInfo pipeline_layout_info{};
    pipeline_layout_info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    pipeline_layout_info.setLayoutCount = 1;
    pipeline_layout_info.pSetLayouts = &set_layout_;
    pipeline_layout_info.pushConstantRangeCount = 1;
    pipeline_layout_info.pPushConstantRanges = &push_range;
    if (vkCreatePipelineLayout(device_, &pipeline_layout_info, nullptr,
                               &pipeline_layout_) != VK_SUCCESS) {
        ws::core::error("ui: r2d init failed - vkCreatePipelineLayout");
        return false;
    }
    name_object(VK_OBJECT_TYPE_PIPELINE_LAYOUT,
                reinterpret_cast<std::uint64_t>(pipeline_layout_),
                "r2d pipeline layout");

    // The pipeline cache every create_pipeline call funnels through (init,
    // a format-drift rebake, a dev hot reload): a rebake reuses the
    // driver's compiled stages instead of recompiling from scratch.
    // In-memory only - two tiny pipelines compile sub-ms, a cache file
    // would only add IO and staleness questions.
    VkPipelineCacheCreateInfo cache_info{};
    cache_info.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO;
    if (vkCreatePipelineCache(device_, &cache_info, nullptr,
                             &pipeline_cache_) != VK_SUCCESS) {
        ws::core::error("ui: r2d init failed - vkCreatePipelineCache");
        return false;
    }

    // create_frame_resources builds the vertex AND index arenas, the tier's
    // descriptor tables and the per-slot chunk pools in one pass.
    if (!create_frame_resources() || !create_pipeline(render_pass)) {
        return false;
    }
    // The mesh path is optional equipment: a failure here (logged inside)
    // leaves 2D fully working and mesh draws skipped, never a startup
    // failure.
    if (create_mesh_resources()) {
        (void)create_mesh_pipeline(render_pass, MeshFormat::generic, true);
        (void)create_mesh_pipeline(render_pass, MeshFormat::generic, false);
        (void)create_mesh_pipeline(render_pass, MeshFormat::voxel, true);
        (void)create_mesh_pipeline(render_pass, MeshFormat::voxel, false);
    }
    return true;
}

bool Renderer2D::on_swapchain_recreated(VkRenderPass render_pass,
                                        VkFormat format,
                                        uint32_t sample_count) {
    render_pass_ = render_pass;
    if ((pipeline_ != VK_NULL_HANDLE && format != format_) ||
        (pipeline_ != VK_NULL_HANDLE && sample_count != sample_count_)) {
        // Format or sample-count drift invalidates the pipelines (both
        // depth modes - they share every other byte of state, and the
        // pass's sample count IS the pipelines' rasterizationSamples).
        // A same-format, same-count resize needs nothing: render passes
        // stay compatible, viewport/scissor are dynamic, extents arrive
        // per flush. The per-frame-slot resources (arenas, descriptor
        // sets) are swapchain-independent and ride through every rebuild
        // untouched.
        vkDestroyPipeline(device_, pipeline_, nullptr);
        vkDestroyPipeline(device_, pipeline_3d_, nullptr);
        pipeline_ = VK_NULL_HANDLE;
        pipeline_3d_ = VK_NULL_HANDLE;
        // The mesh pipeline shares the render pass's attachment formats,
        // so it drifts with them (null-tolerated, like the others).
        vkDestroyPipeline(device_, pipeline_mesh_, nullptr);
        pipeline_mesh_ = VK_NULL_HANDLE;
        vkDestroyPipeline(device_, pipeline_mesh_no_depth_write_, nullptr);
        pipeline_mesh_no_depth_write_ = VK_NULL_HANDLE;
        vkDestroyPipeline(device_, pipeline_voxel_, nullptr);
        pipeline_voxel_ = VK_NULL_HANDLE;
        vkDestroyPipeline(device_, pipeline_voxel_no_depth_write_, nullptr);
        pipeline_voxel_no_depth_write_ = VK_NULL_HANDLE;
    }
    format_ = format;
    sample_count_ = sample_count;
    if (pipeline_ == VK_NULL_HANDLE && !create_pipeline(render_pass)) {
        return false;
    }
    if (mesh_pipeline_layout_ != VK_NULL_HANDLE) {
        if (pipeline_mesh_ == VK_NULL_HANDLE)
            (void)create_mesh_pipeline(render_pass, MeshFormat::generic, true);
        if (pipeline_mesh_no_depth_write_ == VK_NULL_HANDLE)
            (void)create_mesh_pipeline(render_pass, MeshFormat::generic, false);
        if (pipeline_voxel_ == VK_NULL_HANDLE)
            (void)create_mesh_pipeline(render_pass, MeshFormat::voxel, true);
        if (pipeline_voxel_no_depth_write_ == VK_NULL_HANDLE)
            (void)create_mesh_pipeline(render_pass, MeshFormat::voxel, false);
    }
    return true;
}

bool Renderer2D::reload_pipelines() {
    // Dev-only rebake (WS_UI_DEV_SHADER_RELOAD caller in app.cpp). The
    // caller must first retire every in-flight frame (it waits the
    // frame-slot fences): flush() bound draws through the pipelines being
    // destroyed. Render-pass compatibility means the same render_pass_ is
    // still the right rebake input.
    // Build the replacements BEFORE touching the live pipelines: a shader
    // typo during hot reload must keep the last good pipelines rendering.
    // create_pipeline writes the members and nulls them on failure, so park
    // the old handles and restore them if the rebuild fails.
    const VkPipeline old_2d = pipeline_;
    const VkPipeline old_3d = pipeline_3d_;
    pipeline_ = VK_NULL_HANDLE;
    pipeline_3d_ = VK_NULL_HANDLE;
    if (!create_pipeline(render_pass_)) {
        pipeline_ = old_2d;
        pipeline_3d_ = old_3d;
        ws::core::warn("ui: r2d pipeline reload failed - keeping the "
                       "previous pipelines");
        return false;
    }
    vkDestroyPipeline(device_, old_2d, nullptr);  // null-tolerated
    vkDestroyPipeline(device_, old_3d, nullptr);
    return true;
}

void Renderer2D::shutdown() {
    if (device_ == VK_NULL_HANDLE) {
        return;  // never initialized, or already shut down
    }
    vkDeviceWaitIdle(device_);
    // The idle wait retires even the final frame slots that might never be
    // acquired again (for example, when the app closes immediately).
    for (uint32_t slot = 0; slot < kMaxFramesInFlight; ++slot) {
        collect_gpu_timing(slot);
    }
    if (gpu_timestamp_pool_ != VK_NULL_HANDLE) {
        vkDestroyQueryPool(device_, gpu_timestamp_pool_, nullptr);
        gpu_timestamp_pool_ = VK_NULL_HANDLE;
    }
    gpu_timestamp_pending_.fill(false);
    gpu_timestamp_recording_.fill(false);
    timestamp_valid_bits_ = 0;
    timestamp_period_ns_ = 0.0;
    if (pipeline_ != VK_NULL_HANDLE) {
        vkDestroyPipeline(device_, pipeline_, nullptr);
        pipeline_ = VK_NULL_HANDLE;
    }
    if (pipeline_3d_ != VK_NULL_HANDLE) {
        vkDestroyPipeline(device_, pipeline_3d_, nullptr);
        pipeline_3d_ = VK_NULL_HANDLE;
    }
    if (pipeline_mesh_ != VK_NULL_HANDLE) {
        vkDestroyPipeline(device_, pipeline_mesh_, nullptr);
        pipeline_mesh_ = VK_NULL_HANDLE;
    }
    if (pipeline_mesh_no_depth_write_ != VK_NULL_HANDLE) {
        vkDestroyPipeline(device_, pipeline_mesh_no_depth_write_, nullptr);
        pipeline_mesh_no_depth_write_ = VK_NULL_HANDLE;
    }
    if (pipeline_voxel_ != VK_NULL_HANDLE) {
        vkDestroyPipeline(device_, pipeline_voxel_, nullptr);
        pipeline_voxel_ = VK_NULL_HANDLE;
    }
    if (pipeline_voxel_no_depth_write_ != VK_NULL_HANDLE) {
        vkDestroyPipeline(device_, pipeline_voxel_no_depth_write_, nullptr);
        pipeline_voxel_no_depth_write_ = VK_NULL_HANDLE;
    }
    destroy_mesh_resources();
    if (pipeline_layout_ != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(device_, pipeline_layout_, nullptr);
        pipeline_layout_ = VK_NULL_HANDLE;
    }
    if (pipeline_cache_ != VK_NULL_HANDLE) {
        vkDestroyPipelineCache(device_, pipeline_cache_, nullptr);
        pipeline_cache_ = VK_NULL_HANDLE;
    }
    destroy_frame_resources();
    // The wait above already drained every submission, so the retire
    // queue's fences are all satisfied: free those rows directly here
    // (no bookkeeping - the registry dies right below), and the loop
    // after skips what they leave behind (image == VK_NULL_HANDLE
    // marks a freed row: its view is white's, its image already gone).
    for (const RetireEntry& retire : retire_queue_) {
        TextureEntry& entry = textures_[retire.slot];
        if (entry.image != VK_NULL_HANDLE) {
            vkDestroyImageView(device_, entry.view, nullptr);
            gpu_->destroy_image(gfx::handle_to_u64(entry.image), entry.allocation);
            entry.image = VK_NULL_HANDLE;
        }
    }
    retire_queue_.clear();
    for (const TextureEntry& entry : textures_) {
        if (entry.image == VK_NULL_HANDLE) {
            continue;  // freed above, or by the retire drain
        }
        vkDestroyImageView(device_, entry.view, nullptr);
        gpu_->destroy_image(gfx::handle_to_u64(entry.image), entry.allocation);
    }
    textures_.clear();
    // Registry-derived state dies with the registry: after a re-init the
    // old page ids would resolve to rects of unrelated textures - and a
    // stale freelist would hand out rows past the fresh registry's end,
    // so it dies with the pages.
    atlas_pages_.clear();
    page_of_texture_.clear();
    free_slots_.clear();
    table_full_warned_ = false;
    clip_overflow_warned_ = false;
    if (set_layout_ != VK_NULL_HANDLE) {
        vkDestroyDescriptorSetLayout(device_, set_layout_, nullptr);
        set_layout_ = VK_NULL_HANDLE;
    }
    if (sampler_ != VK_NULL_HANDLE) {
        vkDestroySampler(device_, sampler_, nullptr);
        sampler_ = VK_NULL_HANDLE;
    }
    if (upload_fence_ != VK_NULL_HANDLE) {
        vkDestroyFence(device_, upload_fence_, nullptr);
        upload_fence_ = VK_NULL_HANDLE;
    }
    if (upload_pool_ != VK_NULL_HANDLE) {
        vkDestroyCommandPool(device_, upload_pool_, nullptr);
        upload_pool_ = VK_NULL_HANDLE;
    }
    device_ = VK_NULL_HANDLE;
    physical_device_ = VK_NULL_HANDLE;
    gpu_ = nullptr;
    queue_ = VK_NULL_HANDLE;
    render_pass_ = VK_NULL_HANDLE;
}

// --- Renderer2D: GPU helpers -------------------------------------------------

void Renderer2D::name_object(VkObjectType object_type,
                             std::uint64_t handle, const char* name) {
    // Debug-utils names ride the instance extension gfx enables only for
    // validation runs - volk leaves the entry point null otherwise and
    // this no-ops with it, so a plain build names nothing, pays nothing,
    // and the naming call sites stay unconditional.
    if (vkSetDebugUtilsObjectNameEXT == nullptr) {
        return;
    }
    VkDebugUtilsObjectNameInfoEXT info{};
    info.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_OBJECT_NAME_INFO_EXT;
    info.objectType = object_type;
    info.objectHandle = handle;
    info.pObjectName = name;
    vkSetDebugUtilsObjectNameEXT(device_, &info);
}

bool Renderer2D::create_frame_resources() {
    // Nothing here depends on the swapchain, so a resize rebuilds none of
    // it. Everything a frame slot owns is keyed by that slot, whose fence
    // is waited before any recording starts - growth and table rewrites
    // below never race an in-flight command buffer.

    // Descriptor side, per tier.
    if (tier_.bindless) {
        // One global texture table set per frame slot, from one pool. With
        // update-after-bind the table stays writable while its slot's
        // submission is still executing (that IS the feature); the pool
        // flag pairs with the layout's UPDATE_AFTER_BIND_POOL flag.
        VkDescriptorPoolSize pool_size{};
        pool_size.type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        pool_size.descriptorCount =
            kMaxFramesInFlight * batch::kMaxBindlessTextures;
        VkDescriptorPoolCreateInfo pool_info{};
        pool_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        pool_info.maxSets = kMaxFramesInFlight;
        if (tier_.update_after_bind) {
            pool_info.flags = VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT;
        }
        pool_info.poolSizeCount = 1;
        pool_info.pPoolSizes = &pool_size;
        if (vkCreateDescriptorPool(device_, &pool_info, nullptr,
                                   &table_pool_) != VK_SUCCESS) {
            ws::core::error("ui: r2d - vkCreateDescriptorPool failed");
            return false;
        }
        name_object(VK_OBJECT_TYPE_DESCRIPTOR_POOL,
                    reinterpret_cast<std::uint64_t>(table_pool_),
                    "r2d bindless texture table pool");
        const std::vector<VkDescriptorSetLayout> layouts(kMaxFramesInFlight,
                                                         set_layout_);
        VkDescriptorSetAllocateInfo set_info{};
        set_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        set_info.descriptorPool = table_pool_;
        set_info.descriptorSetCount = kMaxFramesInFlight;
        set_info.pSetLayouts = layouts.data();
        table_sets_.resize(kMaxFramesInFlight);
        if (vkAllocateDescriptorSets(device_, &set_info,
                                     table_sets_.data()) != VK_SUCCESS) {
            ws::core::error("ui: r2d - vkAllocateDescriptorSets failed");
            table_sets_.clear();
            return false;
        }

        // Full-white start (the whole table, one write per slot): the
        // fragment shader indexes it dynamically, so every roundable index
        // must hold a valid view at all times - id 0 (white) covers that
        // from frame 1. Writes for texture slots loaded after this land
        // through pending_table_slots_ below.
        const std::size_t infos_count =
            std::size_t(kMaxFramesInFlight) * batch::kMaxBindlessTextures;
        std::vector<VkDescriptorImageInfo> infos(infos_count);
        for (VkDescriptorImageInfo& info : infos) {
            info.sampler = sampler_;
            info.imageView = textures_[kWhiteIndex].view;
            info.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        }
        std::vector<VkWriteDescriptorSet> writes(kMaxFramesInFlight);
        for (uint32_t i = 0; i < kMaxFramesInFlight; ++i) {
            VkWriteDescriptorSet& write = writes[i];
            write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            write.dstSet = table_sets_[i];
            write.dstBinding = 0;
            write.dstArrayElement = 0;
            write.descriptorCount = batch::kMaxBindlessTextures;
            write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            write.pImageInfo =
                &infos[std::size_t(i) * batch::kMaxBindlessTextures];
        }
        vkUpdateDescriptorSets(device_, kMaxFramesInFlight, writes.data(), 0,
                              nullptr);

        // The write above made every binding hold current content, so
        // every bitmap bit starts SET; slots loaded later clear their
        // bits at upload time and land through pending_table_slots_.
        // Nothing has been submitted yet, so every frame slot is idle
        // and takes its writes right now - the no-UAB path never gets a
        // safer moment than this.
        for (std::array<std::uint64_t, batch::kMaxBindlessTextures / 64>&
                 words : table_written_) {
            words.fill(~std::uint64_t(0));
        }
        for (uint32_t slot = 0; slot < kMaxFramesInFlight; ++slot) {
            apply_pending_table_writes(slot);
        }
    } else {
        // Chunked tier: one pool + set per (frame slot, chunk slot), grown
        // by rebuild at flush when the frame needs more chunks.
        // grow_chunk_sets builds each slot's initial pool (capacity 0 ->
        // kInitialChunkCapacity) and white-inits its sets.
        chunk_sets_.resize(kMaxFramesInFlight);
        for (uint32_t slot = 0; slot < kMaxFramesInFlight; ++slot) {
            if (!grow_chunk_sets(slot, batch::kInitialChunkCapacity)) {
                return false;
            }
        }
    }

    // One persistently-mapped vertex and index arena per frame slot, both
    // sized by the INITIAL capacities - the grow helpers double them at
    // flush, the one point the slot is idle. (The index buffer used to be
    // one shared allocation; growth needs the slot-idle flush, and a shared
    // buffer would be bound by the other slot's in-flight submission.)
    arenas_.resize(kMaxFramesInFlight);
    index_arenas_.resize(kMaxFramesInFlight);
    for (uint32_t slot = 0; slot < kMaxFramesInFlight; ++slot) {
        if (!grow_vertex_arena(slot, batch::kInitialVertexCapacity) ||
            !grow_index_arena(slot, batch::kInitialVertexCapacity / 4)) {
            return false;
        }
    }
    return true;
}

void Renderer2D::destroy_frame_resources() {
    for (const FrameArena& arena : arenas_) {
        gpu_->destroy_buffer(gfx::handle_to_u64(arena.buffer), arena.allocation);
    }
    arenas_.clear();
    for (const IndexArena& arena : index_arenas_) {
        gpu_->destroy_buffer(gfx::handle_to_u64(arena.buffer), arena.allocation);
    }
    index_arenas_.clear();
    pending_table_slots_.clear();
    table_written_ = {};  // every bit clear: no tables exist to be stale
    table_sets_.clear();
    if (table_pool_ != VK_NULL_HANDLE) {
        vkDestroyDescriptorPool(device_, table_pool_, nullptr);
        table_pool_ = VK_NULL_HANDLE;
    }
    for (ChunkSets& slot : chunk_sets_) {
        if (slot.pool != VK_NULL_HANDLE) {
            vkDestroyDescriptorPool(device_, slot.pool, nullptr);
            slot.pool = VK_NULL_HANDLE;
        }
        slot.sets.clear();
        slot.capacity = 0;
    }
    chunk_sets_.clear();
}

bool Renderer2D::grow_vertex_arena(uint32_t frame_slot,
                                   std::size_t min_vertices) {
    FrameArena& arena = arenas_[frame_slot];
    std::size_t capacity = arena.capacity == 0
                                ? batch::kInitialVertexCapacity
                                : arena.capacity * 2;
    while (capacity < min_vertices) {
        capacity *= 2;
    }
    // The new buffer replaces the old one wholesale: flush grows BEFORE
    // copying this frame's vertices in, and old frames' bytes are never
    // read again - no content carry-over.
    gfx::BufferOut buffer{};
    const ws::core::Status created = gpu_->create_buffer(
        {static_cast<std::uint64_t>(capacity) * sizeof(batch::Vertex),
         VK_BUFFER_USAGE_VERTEX_BUFFER_BIT},
        buffer);
    if (!created) {
        ws::core::error("ui: r2d - vertex arena growth failed ({} -> {} "
                        "vertices, frame slot {}): {}",
                        arena.capacity, capacity, frame_slot,
                        created.error().message);
        return false;
    }
    if (arena.buffer != VK_NULL_HANDLE) {
        gpu_->destroy_buffer(gfx::handle_to_u64(arena.buffer), arena.allocation);
        ws::core::info("ui: r2d grew frame slot {}'s vertex arena {} -> {} "
                       "vertices",
                       frame_slot, arena.capacity, capacity);
    }
    arena.buffer = gfx::handle_from_u64<VkBuffer>(buffer.buffer);
    arena.allocation = buffer.allocation;
    arena.mapped = static_cast<batch::Vertex*>(buffer.mapped);
    arena.capacity = capacity;
    const std::string name =
        "r2d vertex arena slot " + std::to_string(frame_slot);
    name_object(VK_OBJECT_TYPE_BUFFER,
               reinterpret_cast<std::uint64_t>(arena.buffer), name.c_str());
    return true;
}

bool Renderer2D::grow_index_arena(uint32_t frame_slot, std::size_t min_quads) {
    IndexArena& arena = index_arenas_[frame_slot];
    std::size_t capacity = arena.capacity == 0
                                ? batch::kInitialVertexCapacity / 4
                                : arena.capacity * 2;
    while (capacity < min_quads) {
        capacity *= 2;
    }
    gfx::BufferOut buffer{};
    const ws::core::Status created = gpu_->create_buffer(
        {static_cast<std::uint64_t>(capacity) * 6 * sizeof(std::uint16_t),
         VK_BUFFER_USAGE_INDEX_BUFFER_BIT},
        buffer);
    if (!created) {
        ws::core::error("ui: r2d - index arena growth failed ({} -> {} "
                        "quads, frame slot {}): {}",
                        arena.capacity, capacity, frame_slot,
                        created.error().message);
        return false;
    }
    // No refill: the flush writes each chunk's pattern every frame (the
    // indices are chunk-local u16), so a fresh buffer only needs its
    // capacity - the flush fills exactly what it draws. The fresh bytes
    // are garbage though, so the skip-rewrite cache must not survive
    // them (see IndexArena::layout).
    auto* const indices = static_cast<std::uint16_t*>(buffer.mapped);
    if (arena.buffer != VK_NULL_HANDLE) {
        gpu_->destroy_buffer(gfx::handle_to_u64(arena.buffer), arena.allocation);
        ws::core::info("ui: r2d grew frame slot {}'s index arena {} -> {} "
                       "quads",
                       frame_slot, arena.capacity, capacity);
    }
    arena.buffer = gfx::handle_from_u64<VkBuffer>(buffer.buffer);
    arena.allocation = buffer.allocation;
    arena.mapped = indices;
    arena.capacity = capacity;
    arena.layout.clear();
    arena.contents_valid = false;
    const std::string name =
        "r2d index arena slot " + std::to_string(frame_slot);
    name_object(VK_OBJECT_TYPE_BUFFER,
               reinterpret_cast<std::uint64_t>(arena.buffer), name.c_str());
    return true;
}

void Renderer2D::queue_table_write(uint32_t slot) {
    // The bookkeeping half of every table update: queue the slot and
    // clear its bit in every frame slot, so each one's next
    // apply_pending_table_writes rebinds it. Bit clear = the binding is
    // stale (a fresh upload, or a free whose parked white replaced a
    // dead view); without this a reused slot would ride its old SET bit
    // and never rebind.
    pending_table_slots_.push_back(slot);
    const std::uint64_t bit = std::uint64_t(1) << (slot & 63u);
    for (auto& words : table_written_) {
        words[slot >> 6] &= ~bit;
    }
}

void Renderer2D::apply_pending_table_writes(uint32_t frame_slot) {
    // Bindless tier only. table_written_ is the whole state: a SET bit
    // means this frame slot's binding already holds that texture slot's
    // current content, so the todo is exactly the queued slots whose bit
    // is clear HERE. Texture loads are setup-granularity, so the small
    // vectors are fine - this never runs inside a render loop.
    std::vector<std::uint32_t> todo;
    auto& written = table_written_[frame_slot];
    for (std::uint32_t slot : pending_table_slots_) {
        const std::uint64_t bit = std::uint64_t(1) << (slot & 63u);
        if ((written[slot >> 6] & bit) == 0) {
            todo.push_back(slot);
        }
    }
    if (!todo.empty()) {
        std::vector<VkDescriptorImageInfo> infos(todo.size());
        std::vector<VkWriteDescriptorSet> writes(todo.size());
        for (std::size_t i = 0; i < todo.size(); ++i) {
            infos[i].sampler = sampler_;
            infos[i].imageView = textures_[todo[i]].view;
            infos[i].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            VkWriteDescriptorSet& write = writes[i];
            write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            write.dstSet = table_sets_[frame_slot];
            write.dstBinding = 0;
            write.dstArrayElement = todo[i];
            write.descriptorCount = 1;
            write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            write.pImageInfo = &infos[i];
        }
        vkUpdateDescriptorSets(device_, uint32_t(writes.size()),
                               writes.data(), 0, nullptr);
        for (std::uint32_t slot : todo) {
            written[slot >> 6] |= std::uint64_t(1) << (slot & 63u);
        }
    }
    // No early return on an empty todo: init's own calls arrive with
    // every bit SET and must still drain. A slot leaves the queue only
    // when EVERY frame slot's bit is set (the queue holds just the
    // short tail between slots); duplicate entries are harmless - an
    // already-set bit contributes no write, and the drain removes all
    // copies together.
    pending_table_slots_.erase(
        std::remove_if(pending_table_slots_.begin(),
                       pending_table_slots_.end(),
                       [this](std::uint32_t slot) {
                           const std::uint64_t bit =
                               std::uint64_t(1) << (slot & 63u);
                           for (const auto& words : table_written_) {
                               if ((words[slot >> 6] & bit) == 0) {
                                   return false;  // a frame slot owes it
                               }
                           }
                           return true;
                       }),
        pending_table_slots_.end());
}

void Renderer2D::free_retired_textures() {
    // The drain at flush entry. An entry is due once the submission
    // clock reaches its free_at: this flush's acquire waited the fence
    // its slot's previous submit signaled - the submit
    // kMaxFramesInFlight back - and by the same acquire chain every
    // submit before that, which includes the destroy's frame (the last
    // that could have recorded the old image; the generation bump
    // already rejected everything later). Dropped frames never submit
    // and never advance the clock, so a quiet stretch only delays the
    // free - the stamp is a lower bound, later is always safe.
    for (auto it = retire_queue_.begin(); it != retire_queue_.end();) {
        if (frame_index_ < it->free_at) {
            ++it;
            continue;
        }
        TextureEntry& entry = textures_[it->slot];
        vkDestroyImageView(device_, entry.view, nullptr);
        gpu_->destroy_image(gfx::handle_to_u64(entry.image), entry.allocation);
        // Park the row on white: the chunked tier rebuilds its chunk
        // tables from textures_[slot].view every flush, and the
        // bindless rebind queued below writes the same field - no table
        // can ever hold (or read) a dead view. The row keeps its bumped
        // generation, which is what rejects stale handles against the
        // empty slot.
        entry.view = textures_[kWhiteIndex].view;
        entry.image = VK_NULL_HANDLE;
        entry.allocation = 0;
        if (it->slot < page_of_texture_.size()) {
            page_of_texture_[it->slot] = kNoAtlasPage;
        }
        if (tier_.bindless) {
            queue_table_write(it->slot);
        }
        free_slots_.push_back(it->slot);
        it = retire_queue_.erase(it);
    }
}

bool Renderer2D::grow_chunk_sets(uint32_t frame_slot, uint32_t min_chunks) {
    // Chunked tier only. Grows the slot's chunk-set pool to min_chunks by
    // rebuilding it bigger: the slot's fence is waited (flush) or nothing
    // was submitted yet (init), so the old pool and its sets are
    // unreferenced. New sets start fully white - the shader indexes the
    // table dynamically, so every slot of a bound set must hold a valid
    // view at all times.
    ChunkSets& slot_sets = chunk_sets_[frame_slot];
    uint32_t capacity = slot_sets.capacity == 0
                             ? batch::kInitialChunkCapacity
                             : slot_sets.capacity * 2;
    while (capacity < min_chunks) {
        capacity *= 2;
    }
    VkDescriptorPoolSize pool_size{};
    pool_size.type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    pool_size.descriptorCount =
        capacity * static_cast<uint32_t>(batch::kMaxTexturesPerChunk);
    VkDescriptorPoolCreateInfo pool_info{};
    pool_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    pool_info.maxSets = capacity;
    pool_info.poolSizeCount = 1;
    pool_info.pPoolSizes = &pool_size;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    if (vkCreateDescriptorPool(device_, &pool_info, nullptr, &pool) !=
        VK_SUCCESS) {
        ws::core::error("ui: r2d - chunk-set pool growth failed ({} -> {} "
                        "sets, frame slot {})",
                        slot_sets.capacity, capacity, frame_slot);
        return false;
    }
    const std::string name =
        "r2d chunk set pool slot " + std::to_string(frame_slot);
    name_object(VK_OBJECT_TYPE_DESCRIPTOR_POOL,
               reinterpret_cast<std::uint64_t>(pool), name.c_str());
    const std::vector<VkDescriptorSetLayout> layouts(capacity, set_layout_);
    VkDescriptorSetAllocateInfo set_info{};
    set_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    set_info.descriptorPool = pool;
    set_info.descriptorSetCount = capacity;
    set_info.pSetLayouts = layouts.data();
    std::vector<VkDescriptorSet> sets(capacity);
    if (vkAllocateDescriptorSets(device_, &set_info, sets.data()) !=
        VK_SUCCESS) {
        ws::core::error("ui: r2d - chunk-set allocation failed ({} sets, "
                        "frame slot {})",
                        capacity, frame_slot);
        vkDestroyDescriptorPool(device_, pool, nullptr);
        return false;
    }
    // Full-white start for every new set, then swap only once everything
    // succeeded - a failed growth leaves the old pool bound and valid.
    const std::size_t infos_count =
        std::size_t(capacity) * batch::kMaxTexturesPerChunk;
    std::vector<VkDescriptorImageInfo> infos(infos_count);
    for (VkDescriptorImageInfo& info : infos) {
        info.sampler = sampler_;
        info.imageView = textures_[kWhiteIndex].view;
        info.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    }
    std::vector<VkWriteDescriptorSet> writes(capacity);
    for (uint32_t i = 0; i < capacity; ++i) {
        VkWriteDescriptorSet& write = writes[i];
        write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        write.dstSet = sets[i];
        write.dstBinding = 0;
        write.dstArrayElement = 0;
        write.descriptorCount = batch::kMaxTexturesPerChunk;
        write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        write.pImageInfo =
            &infos[std::size_t(i) * batch::kMaxTexturesPerChunk];
    }
    vkUpdateDescriptorSets(device_, capacity, writes.data(), 0, nullptr);
    if (slot_sets.pool != VK_NULL_HANDLE) {
        // Destroys the old pool AND its sets in one call - sets are freed
        // with their pool, never individually.
        vkDestroyDescriptorPool(device_, slot_sets.pool, nullptr);
        ws::core::info("ui: r2d grew frame slot {}'s chunk sets {} -> {}",
                       frame_slot, slot_sets.capacity, capacity);
    }
    slot_sets.pool = pool;
    slot_sets.sets = std::move(sets);
    slot_sets.capacity = capacity;
    return true;
}

bool Renderer2D::create_pipeline(VkRenderPass render_pass) {
    // The stages come from the provider: the committed spirv.h words by
    // default, the hot-reloaded set in a WS_UI_DEV_SHADER_RELOAD build.
    // The frag stage is the tier's variant - the global-table
    // (nonuniformEXT) shader or the chunked 32-slot one, fixed at init.
    const spirv::ShaderWords vert_words = spirv::vert_words();
    const spirv::ShaderWords frag_words = spirv::frag_words(tier_.bindless);
    std::uint64_t vert_raw = 0;
    const ws::core::Status vert_module = gpu_->create_shader_module(
        vert_words.words, vert_words.count, &vert_raw);
    if (!vert_module) {
        ws::core::error("ui: r2d - vertex shader module creation failed: {}",
                        vert_module.error().message);
        return false;
    }
    std::uint64_t frag_raw = 0;
    const ws::core::Status frag_module = gpu_->create_shader_module(
        frag_words.words, frag_words.count, &frag_raw);
    if (!frag_module) {
        gpu_->destroy_shader_module(vert_raw);  // the pair is broken
        ws::core::error("ui: r2d - fragment shader module creation failed: {}",
                        frag_module.error().message);
        return false;
    }
    const VkShaderModule vert = gfx::handle_from_u64<VkShaderModule>(vert_raw);
    const VkShaderModule frag = gfx::handle_from_u64<VkShaderModule>(frag_raw);

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vert;
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = frag;
    stages[1].pName = "main";

    // The batch::Vertex layout, comment-tied to shaders/batch.vert and the
    // 40-byte static_assert in batch_core.h.
    VkVertexInputBindingDescription vertex_binding{};
    vertex_binding.stride = static_cast<uint32_t>(sizeof(batch::Vertex));
    VkVertexInputAttributeDescription attributes[4] = {
        {0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0},      // a_pos
        {1, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 12},  // a_color
        {2, 0, VK_FORMAT_R32G32_SFLOAT, 28},        // a_uv
        {3, 0, VK_FORMAT_R32_SFLOAT, 36},           // a_tex_index
    };
    VkPipelineVertexInputStateCreateInfo vertex_input{};
    vertex_input.sType =
        VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vertex_input.vertexBindingDescriptionCount = 1;
    vertex_input.pVertexBindingDescriptions = &vertex_binding;
    vertex_input.vertexAttributeDescriptionCount = 4;
    vertex_input.pVertexAttributeDescriptions = attributes;

    VkPipelineInputAssemblyStateCreateInfo input_assembly{};
    input_assembly.sType =
        VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    input_assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

    // Viewport/scissor are dynamic: extents arrive per flush, so a resize
    // rebuilds nothing here.
    VkPipelineViewportStateCreateInfo viewport_state{};
    viewport_state.sType =
        VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewport_state.viewportCount = 1;
    viewport_state.scissorCount = 1;
    VkDynamicState dynamic_states[2] = {VK_DYNAMIC_STATE_VIEWPORT,
                                        VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic{};
    dynamic.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dynamic.dynamicStateCount = 2;
    dynamic.pDynamicStates = dynamic_states;

    VkPipelineRasterizationStateCreateInfo rasterization{};
    rasterization.sType =
        VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rasterization.polygonMode = VK_POLYGON_MODE_FILL;
    rasterization.cullMode = VK_CULL_MODE_NONE;
    rasterization.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rasterization.lineWidth = 1.0f;

    // Two depth modes, one pipeline each, everything else shared below:
    // - depth_off is the 2D pipeline's state, byte-identical to the
    //   single-pipeline era: test off, write off, compare ALWAYS. 2D is pure
    //   painter's order (the sort built it) and MUST never touch depth.
    // - depth_on is the 3D pipeline: LEQUAL so equal depths keep submission
    //   order (the stable sort's), depth-write on so nearer geometry
    //   occludes.
    VkPipelineDepthStencilStateCreateInfo depth_off{};
    depth_off.sType =
        VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    depth_off.depthCompareOp = VK_COMPARE_OP_ALWAYS;
    VkPipelineDepthStencilStateCreateInfo depth_on{};
    depth_on.sType =
        VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    depth_on.depthTestEnable = VK_TRUE;
    depth_on.depthWriteEnable = VK_TRUE;
    depth_on.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;

    VkPipelineMultisampleStateCreateInfo multisample{};
    multisample.sType =
        VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    multisample.rasterizationSamples = static_cast<VkSampleCountFlagBits>(sample_count_);
    multisample.minSampleShading = 1.0f;

    // Classic src-alpha blend; the alpha channel itself composites over
    // ONE_MINUS_SRC_ALPHA, the same attachment blend the ImGui backend uses.
    VkPipelineColorBlendAttachmentState blend_attachment{};
    blend_attachment.blendEnable = VK_TRUE;
    blend_attachment.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
    blend_attachment.dstColorBlendFactor =
        VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blend_attachment.colorBlendOp = VK_BLEND_OP_ADD;
    blend_attachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    blend_attachment.dstAlphaBlendFactor =
        VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blend_attachment.alphaBlendOp = VK_BLEND_OP_ADD;
    blend_attachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT |
                                      VK_COLOR_COMPONENT_G_BIT |
                                      VK_COLOR_COMPONENT_B_BIT |
                                      VK_COLOR_COMPONENT_A_BIT;

    VkPipelineColorBlendStateCreateInfo blend{};
    blend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    blend.attachmentCount = 1;
    blend.pAttachments = &blend_attachment;

    VkGraphicsPipelineCreateInfo pipeline_info{};
    pipeline_info.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    pipeline_info.stageCount = 2;
    pipeline_info.pStages = stages;
    pipeline_info.pVertexInputState = &vertex_input;
    pipeline_info.pInputAssemblyState = &input_assembly;
    pipeline_info.pViewportState = &viewport_state;
    pipeline_info.pRasterizationState = &rasterization;
    pipeline_info.pMultisampleState = &multisample;
    pipeline_info.pColorBlendState = &blend;
    pipeline_info.pDynamicState = &dynamic;
    pipeline_info.layout = pipeline_layout_;
    pipeline_info.renderPass = render_pass;
    pipeline_info.subpass = 0;
    // One create info, two depth states: the pipelines share everything
    // (shaders, layout, render pass) - only the depth mode differs, so the
    // swap below is the whole difference between them. Both run through
    // pipeline_cache_, so whichever path reached this function (init, a
    // format-drift rebake, a dev hot reload) reuses the driver's compiled
    // stages from the creates before it.
    pipeline_info.pDepthStencilState = &depth_off;
    const VkResult err_2d = vkCreateGraphicsPipelines(
        device_, pipeline_cache_, 1, &pipeline_info, nullptr, &pipeline_);
    pipeline_info.pDepthStencilState = &depth_on;
    const VkResult err_3d = vkCreateGraphicsPipelines(
        device_, pipeline_cache_, 1, &pipeline_info, nullptr, &pipeline_3d_);
    gpu_->destroy_shader_module(gfx::handle_to_u64(vert));  // baked into the pipelines
    gpu_->destroy_shader_module(gfx::handle_to_u64(frag));
    if (err_2d != VK_SUCCESS || err_3d != VK_SUCCESS) {
        // Both in lockstep or neither: the callers (shutdown, the drift
        // path) tolerate nulls, and flush checks one - they must agree.
        vkDestroyPipeline(device_, pipeline_, nullptr);
        vkDestroyPipeline(device_, pipeline_3d_, nullptr);
        pipeline_ = VK_NULL_HANDLE;
        pipeline_3d_ = VK_NULL_HANDLE;
        ws::core::error(
            "ui: r2d - vkCreateGraphicsPipelines failed ({}, {})",
            static_cast<int>(err_2d), static_cast<int>(err_3d));
        return false;
    }
    name_object(VK_OBJECT_TYPE_PIPELINE,
                reinterpret_cast<std::uint64_t>(pipeline_),
                "r2d pipeline (2D painter)");
    name_object(VK_OBJECT_TYPE_PIPELINE,
                reinterpret_cast<std::uint64_t>(pipeline_3d_),
                "r2d pipeline (3D depth-tested)");
    return true;
}

// --- Renderer2D: the mesh path's device half (r3d, Phase 2) -------------------

bool Renderer2D::create_mesh_resources() {
    const ws::core::Status arena = mesh_arena_.init(*gpu_, mesh_arena_desc_);
    if (!arena) {
        ws::core::error("ui: r3d - mesh path disabled (buffer arena): {}",
                        arena.error().message);
        return false;
    }
    // The shadow map's objects first: the scene layout below bakes the
    // comparison sampler in as an immutable sampler.
    if (!create_shadow_resources()) {
        ws::core::error("ui: r3d - mesh path disabled (shadow resources)");
        destroy_mesh_resources();
        return false;
    }
    // Set 1: the frame slot's scene - binding 0 the block (the lights + the
    // shadow matrix), binding 1 the slot's shadow map; fragment-only.
    VkDescriptorSetLayoutBinding binding[2]{};
    binding[0].binding = 0;
    binding[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    binding[0].descriptorCount = 1;
    binding[0].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    binding[1].binding = 1;
    binding[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    binding[1].descriptorCount = 1;
    binding[1].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    binding[1].pImmutableSamplers = &shadow_sampler_;
    VkDescriptorSetLayoutCreateInfo layout_info{};
    layout_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    layout_info.bindingCount = 2;
    layout_info.pBindings = binding;
    if (vkCreateDescriptorSetLayout(device_, &layout_info, nullptr,
                                    &scene_set_layout_) != VK_SUCCESS) {
        ws::core::error("ui: r3d - mesh path disabled (scene set layout)");
        destroy_mesh_resources();
        return false;
    }
    name_object(VK_OBJECT_TYPE_DESCRIPTOR_SET_LAYOUT,
                reinterpret_cast<std::uint64_t>(scene_set_layout_),
                "r3d scene block layout");

    // The mesh pipeline layout: set 0 = the SAME texture-table layout the
    // batch pipelines use, set 1 = the scene block, one push range over the
    // whole MeshPush for both stages.
    const VkDescriptorSetLayout set_layouts[2] = {set_layout_,
                                                  scene_set_layout_};
    VkPushConstantRange push_range{};
    push_range.stageFlags =
        VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    push_range.size = static_cast<uint32_t>(sizeof(r3d::detail::MeshPush));
    VkPipelineLayoutCreateInfo pipeline_layout_info{};
    pipeline_layout_info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    pipeline_layout_info.setLayoutCount = 2;
    pipeline_layout_info.pSetLayouts = set_layouts;
    pipeline_layout_info.pushConstantRangeCount = 1;
    pipeline_layout_info.pPushConstantRanges = &push_range;
    if (vkCreatePipelineLayout(device_, &pipeline_layout_info, nullptr,
                               &mesh_pipeline_layout_) != VK_SUCCESS) {
        ws::core::error("ui: r3d - mesh path disabled (pipeline layout)");
        destroy_mesh_resources();
        return false;
    }
    name_object(VK_OBJECT_TYPE_PIPELINE_LAYOUT,
                reinterpret_cast<std::uint64_t>(mesh_pipeline_layout_),
                "r3d mesh pipeline layout");

    // One scene set + one mapped uniform buffer per frame slot.
    VkDescriptorPoolSize pool_sizes[2]{};
    pool_sizes[0].type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    pool_sizes[0].descriptorCount = kMaxFramesInFlight;
    pool_sizes[1].type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    pool_sizes[1].descriptorCount = kMaxFramesInFlight;
    VkDescriptorPoolCreateInfo pool_info{};
    pool_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    pool_info.maxSets = kMaxFramesInFlight;
    pool_info.poolSizeCount = 2;
    pool_info.pPoolSizes = pool_sizes;
    if (vkCreateDescriptorPool(device_, &pool_info, nullptr, &scene_pool_) !=
        VK_SUCCESS) {
        ws::core::error("ui: r3d - mesh path disabled (scene pool)");
        destroy_mesh_resources();
        return false;
    }
    std::vector<VkDescriptorSetLayout> layouts(kMaxFramesInFlight,
                                               scene_set_layout_);
    VkDescriptorSetAllocateInfo set_info{};
    set_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    set_info.descriptorPool = scene_pool_;
    set_info.descriptorSetCount = kMaxFramesInFlight;
    set_info.pSetLayouts = layouts.data();
    std::vector<VkDescriptorSet> sets(kMaxFramesInFlight);
    if (vkAllocateDescriptorSets(device_, &set_info, sets.data()) !=
        VK_SUCCESS) {
        ws::core::error("ui: r3d - mesh path disabled (scene sets)");
        destroy_mesh_resources();
        return false;
    }
    scene_slots_.assign(kMaxFramesInFlight, SceneSlot{});
    const r3d::detail::SceneBlock initial = r3d::detail::make_scene_block(light_);
    for (uint32_t slot = 0; slot < kMaxFramesInFlight; ++slot) {
        SceneSlot& scene = scene_slots_[slot];
        scene.set = sets[slot];
        gfx::BufferOut buffer{};
        const ws::core::Status created = gpu_->create_buffer(
            {sizeof(r3d::detail::SceneBlock),
             VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT},
            buffer);
        if (!created) {
            ws::core::error("ui: r3d - mesh path disabled (scene buffer, "
                            "frame slot {}): {}",
                            slot, created.error().message);
            destroy_mesh_resources();
            return false;
        }
        scene.buffer = gfx::handle_from_u64<VkBuffer>(buffer.buffer);
        scene.allocation = buffer.allocation;
        scene.mapped = buffer.mapped;
        std::memcpy(scene.mapped, &initial, sizeof initial);
        gpu_->flush_buffer(scene.allocation, 0, sizeof initial);
        const std::string name = "r3d scene block slot " + std::to_string(slot);
        name_object(VK_OBJECT_TYPE_BUFFER,
                    reinterpret_cast<std::uint64_t>(scene.buffer), name.c_str());

        VkDescriptorBufferInfo info{};
        info.buffer = scene.buffer;
        info.range = sizeof(r3d::detail::SceneBlock);
        VkDescriptorImageInfo shadow_image{};
        shadow_image.sampler = shadow_sampler_;
        shadow_image.imageView = shadow_slots_[slot].view;
        shadow_image.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
        VkWriteDescriptorSet writes[2]{};
        writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[0].dstSet = scene.set;
        writes[0].dstBinding = 0;
        writes[0].descriptorCount = 1;
        writes[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        writes[0].pBufferInfo = &info;
        writes[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[1].dstSet = scene.set;
        writes[1].dstBinding = 1;
        writes[1].descriptorCount = 1;
        writes[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        writes[1].pImageInfo = &shadow_image;
        vkUpdateDescriptorSets(device_, 2, writes, 0, nullptr);
    }
    return true;
}

void Renderer2D::destroy_mesh_resources() {
    // Null-tolerant throughout: create_mesh_resources calls this on its
    // own partial failures. The caller (shutdown) has already waited the
    // device idle, so nothing below is referenced by a submission.
    for (const MeshEntry& entry : meshes_) {
        if (entry.gpu_allocation != 0) {
            (void)mesh_arena_.release(entry.gpu_allocation);
        }
    }
    for (const MeshRetireEntry& retire : mesh_retire_queue_) {
        (void)mesh_arena_.release(retire.allocation);
    }
    // The registry dies with its buffers: after a re-init, an old handle's
    // slot is out of the (empty) table and fails the alive check.
    meshes_.clear();
    free_mesh_slots_.clear();
    mesh_retire_queue_.clear();
    mesh_buffer_retire_queue_.clear();
    mesh_relocation_scratch_.clear();
    mesh_buffer_retire_scratch_.clear();
    mesh_arena_.shutdown();
    for (const SceneSlot& scene : scene_slots_) {
        if (scene.buffer != VK_NULL_HANDLE) {
            gpu_->destroy_buffer(gfx::handle_to_u64(scene.buffer),
                                 scene.allocation);
        }
    }
    scene_slots_.clear();
    if (scene_pool_ != VK_NULL_HANDLE) {
        vkDestroyDescriptorPool(device_, scene_pool_, nullptr);
        scene_pool_ = VK_NULL_HANDLE;
    }
    if (mesh_pipeline_layout_ != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(device_, mesh_pipeline_layout_, nullptr);
        mesh_pipeline_layout_ = VK_NULL_HANDLE;
    }
    if (scene_set_layout_ != VK_NULL_HANDLE) {
        vkDestroyDescriptorSetLayout(device_, scene_set_layout_, nullptr);
        scene_set_layout_ = VK_NULL_HANDLE;
    }
    // After the layout that bakes its sampler in, and after the sets that
    // point at its images.
    destroy_shadow_resources();
}

bool Renderer2D::create_mesh_pipeline(VkRenderPass render_pass,
                                       MeshFormat format, bool depth_write) {
    VkPipeline& target_pipeline = format == MeshFormat::voxel
        ? (depth_write ? pipeline_voxel_ : pipeline_voxel_no_depth_write_)
        : (depth_write ? pipeline_mesh_ : pipeline_mesh_no_depth_write_);
    const spirv::ShaderWords vert_words = format == MeshFormat::voxel
        ? spirv::voxel_vert_words() : spirv::mesh_vert_words();
    const spirv::ShaderWords frag_words = format == MeshFormat::voxel
        ? spirv::voxel_frag_words(tier_.bindless)
        : spirv::mesh_frag_words(tier_.bindless);
    std::uint64_t vert_raw = 0;
    const ws::core::Status vert_module = gpu_->create_shader_module(
        vert_words.words, vert_words.count, &vert_raw);
    if (!vert_module) {
        ws::core::error("ui: r3d - mesh vertex shader module failed: {}",
                        vert_module.error().message);
        return false;
    }
    std::uint64_t frag_raw = 0;
    const ws::core::Status frag_module = gpu_->create_shader_module(
        frag_words.words, frag_words.count, &frag_raw);
    if (!frag_module) {
        gpu_->destroy_shader_module(vert_raw);
        ws::core::error("ui: r3d - mesh fragment shader module failed: {}",
                        frag_module.error().message);
        return false;
    }
    const VkShaderModule vert = gfx::handle_from_u64<VkShaderModule>(vert_raw);
    const VkShaderModule frag = gfx::handle_from_u64<VkShaderModule>(frag_raw);

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vert;
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = frag;
    stages[1].pName = "main";

    // Vertex layouts are comment-tied to the public static_asserts. The
    // packed RGBA16 attribute supplies position.xyz plus the two UV bytes;
    // the surface attribute supplies (tile, face, AO, light) in one uvec4.
    VkVertexInputBindingDescription vertex_binding{};
    VkVertexInputAttributeDescription generic_attributes[3] = {
        {0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(r3d::Vertex3D, pos)},
        {1, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(r3d::Vertex3D, normal)},
        {2, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(r3d::Vertex3D, uv)},
    };
    VkVertexInputAttributeDescription voxel_attributes[2] = {
        {0, 0, VK_FORMAT_R16G16B16A16_UINT, offsetof(r3d::VoxelVertex, pos)},
        {1, 0, VK_FORMAT_R8G8B8A8_UINT, offsetof(r3d::VoxelVertex, tile)},
    };
    vertex_binding.stride = static_cast<uint32_t>(
        format == MeshFormat::voxel ? sizeof(r3d::VoxelVertex)
                                    : sizeof(r3d::Vertex3D));
    VkPipelineVertexInputStateCreateInfo vertex_input{};
    vertex_input.sType =
        VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vertex_input.vertexBindingDescriptionCount = 1;
    vertex_input.pVertexBindingDescriptions = &vertex_binding;
    vertex_input.vertexAttributeDescriptionCount =
        format == MeshFormat::voxel ? 2u : 3u;
    vertex_input.pVertexAttributeDescriptions = format == MeshFormat::voxel
        ? voxel_attributes : generic_attributes;

    VkPipelineInputAssemblyStateCreateInfo input_assembly{};
    input_assembly.sType =
        VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    input_assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

    VkPipelineViewportStateCreateInfo viewport_state{};
    viewport_state.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewport_state.viewportCount = 1;
    viewport_state.scissorCount = 1;
    VkDynamicState dynamic_states[2] = {VK_DYNAMIC_STATE_VIEWPORT,
                                        VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic{};
    dynamic.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dynamic.dynamicStateCount = 2;
    dynamic.pDynamicStates = dynamic_states;

    // Closed surfaces: back faces are never visible, so cull them. Which
    // winding is FRONT is pinned by the suite (kMeshFrontFaceCcw) against
    // the generators and the y-down camera matrix.
    VkPipelineRasterizationStateCreateInfo rasterization{};
    rasterization.sType =
        VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rasterization.polygonMode = VK_POLYGON_MODE_FILL;
    rasterization.cullMode = VK_CULL_MODE_BACK_BIT;
    rasterization.frontFace = r3d::detail::kMeshFrontFaceCcw
                                  ? VK_FRONT_FACE_COUNTER_CLOCKWISE
                                  : VK_FRONT_FACE_CLOCKWISE;
    rasterization.lineWidth = 1.0f;

    // Both variants depth-test LEQUAL. Opaque geometry writes depth; the
    // alpha-friendly variant leaves the depth buffer untouched so fully
    // transparent texels reveal the already-rendered opaque world.
    VkPipelineDepthStencilStateCreateInfo depth{};
    depth.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    depth.depthTestEnable = VK_TRUE;
    depth.depthWriteEnable = depth_write ? VK_TRUE : VK_FALSE;
    depth.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;

    VkPipelineMultisampleStateCreateInfo multisample{};
    multisample.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    multisample.rasterizationSamples = static_cast<VkSampleCountFlagBits>(sample_count_);
    multisample.minSampleShading = 1.0f;

    // The same attachment blend as the batch pipelines (src-alpha over).
    // A translucent tint still writes depth - no OIT, documented.
    VkPipelineColorBlendAttachmentState blend_attachment{};
    blend_attachment.blendEnable = VK_TRUE;
    blend_attachment.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
    blend_attachment.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blend_attachment.colorBlendOp = VK_BLEND_OP_ADD;
    blend_attachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    blend_attachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blend_attachment.alphaBlendOp = VK_BLEND_OP_ADD;
    blend_attachment.colorWriteMask =
        VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
        VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo blend{};
    blend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    blend.attachmentCount = 1;
    blend.pAttachments = &blend_attachment;

    VkGraphicsPipelineCreateInfo pipeline_info{};
    pipeline_info.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    pipeline_info.stageCount = 2;
    pipeline_info.pStages = stages;
    pipeline_info.pVertexInputState = &vertex_input;
    pipeline_info.pInputAssemblyState = &input_assembly;
    pipeline_info.pViewportState = &viewport_state;
    pipeline_info.pRasterizationState = &rasterization;
    pipeline_info.pMultisampleState = &multisample;
    pipeline_info.pDepthStencilState = &depth;
    pipeline_info.pColorBlendState = &blend;
    pipeline_info.pDynamicState = &dynamic;
    pipeline_info.layout = mesh_pipeline_layout_;
    pipeline_info.renderPass = render_pass;
    pipeline_info.subpass = 0;
    const VkResult err = vkCreateGraphicsPipelines(
        device_, pipeline_cache_, 1, &pipeline_info, nullptr, &target_pipeline);
    gpu_->destroy_shader_module(gfx::handle_to_u64(vert));  // baked in
    gpu_->destroy_shader_module(gfx::handle_to_u64(frag));
    if (err != VK_SUCCESS) {
        target_pipeline = VK_NULL_HANDLE;
        ws::core::error("ui: r3d - {} mesh pipeline creation failed ({}); "
                        "that depth mode will fall back to the opaque pipeline",
                        depth_write ? "opaque" : "alpha-friendly",
                        static_cast<int>(err));
        return false;
    }
    name_object(VK_OBJECT_TYPE_PIPELINE,
                reinterpret_cast<std::uint64_t>(target_pipeline),
                format == MeshFormat::voxel
                    ? (depth_write ? "r3d voxel pipeline (depth write)"
                                   : "r3d voxel pipeline (no depth write)")
                    : (depth_write ? "r3d mesh pipeline (depth write)"
                                   : "r3d mesh pipeline (no depth write)"));
    return true;
}

bool Renderer2D::create_shadow_resources() {
    // A format that is a depth attachment AND a linearly-filterable sampled
    // image (the comparison taps are bilinear): 32-bit float when the device
    // offers it, 16-bit unorm (guaranteed) otherwise.
    const VkFormatFeatureFlags wanted =
        VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT |
        VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
        VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    for (const VkFormat candidate : {VK_FORMAT_D32_SFLOAT, VK_FORMAT_D16_UNORM}) {
        VkFormatProperties props{};
        vkGetPhysicalDeviceFormatProperties(physical_device_, candidate, &props);
        if ((props.optimalTilingFeatures & wanted) == wanted) {
            shadow_format_ = candidate;
            break;
        }
    }
    if (shadow_format_ == VK_FORMAT_UNDEFINED) {
        ws::core::error("ui: r3d - no depth format supports shadow sampling");
        return false;
    }

    // The comparison sampler: a lookup returns the lit FRACTION (the depth
    // compare, bilinearly filtered), and outside the map reads as fully lit
    // (a white border = depth 1.0).
    VkSamplerCreateInfo sampler_info{};
    sampler_info.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    sampler_info.magFilter = VK_FILTER_LINEAR;
    sampler_info.minFilter = VK_FILTER_LINEAR;
    sampler_info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sampler_info.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    sampler_info.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    sampler_info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    sampler_info.compareEnable = VK_TRUE;
    sampler_info.compareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
    sampler_info.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;
    if (vkCreateSampler(device_, &sampler_info, nullptr, &shadow_sampler_) !=
        VK_SUCCESS) {
        return false;
    }

    // The depth-only pass. The map lives in READ_ONLY between uses (initial
    // AND final), so a frame that records no shadow pass still leaves a
    // samplable image behind; the clear makes the old contents irrelevant.
    VkAttachmentDescription depth{};
    depth.format = shadow_format_;
    depth.samples = VK_SAMPLE_COUNT_1_BIT;
    depth.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    depth.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    depth.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    depth.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    depth.initialLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
    depth.finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
    VkAttachmentReference depth_ref{
        0, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.pDepthStencilAttachment = &depth_ref;
    VkSubpassDependency deps[2]{};
    // Last frame's fragment reads of this map are done before the pass
    // overwrites it (the slot's fence already guarantees it; this makes the
    // pass self-contained)...
    deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
    deps[0].dstSubpass = 0;
    deps[0].srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    deps[0].dstStageMask = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                           VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    deps[0].srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
    deps[0].dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    // ...and the main pass's fragment shader sees the finished map.
    deps[1].srcSubpass = 0;
    deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
    deps[1].srcStageMask = VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    deps[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    deps[1].srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    deps[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    VkRenderPassCreateInfo pass_info{};
    pass_info.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    pass_info.attachmentCount = 1;
    pass_info.pAttachments = &depth;
    pass_info.subpassCount = 1;
    pass_info.pSubpasses = &subpass;
    pass_info.dependencyCount = 2;
    pass_info.pDependencies = deps;
    if (vkCreateRenderPass(device_, &pass_info, nullptr, &shadow_pass_) !=
        VK_SUCCESS) {
        return false;
    }

    // One map per frame slot.
    shadow_slots_.assign(kMaxFramesInFlight, ShadowSlot{});
    for (std::uint32_t slot = 0; slot < kMaxFramesInFlight; ++slot) {
        ShadowSlot& map = shadow_slots_[slot];
        gfx::ImageOut image{};
        const ws::core::Status created = gpu_->create_image(
            {shadow_map_size_, shadow_map_size_,
             static_cast<std::uint32_t>(shadow_format_),
             VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT |
                 VK_IMAGE_USAGE_SAMPLED_BIT,
             1},
            image);
        if (!created) {
            ws::core::error("ui: r3d - shadow map allocation failed: {}",
                            created.error().message);
            return false;
        }
        map.image = gfx::handle_from_u64<VkImage>(image.image);
        map.allocation = image.allocation;
        VkImageViewCreateInfo view{};
        view.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        view.image = map.image;
        view.viewType = VK_IMAGE_VIEW_TYPE_2D;
        view.format = shadow_format_;
        view.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
        if (vkCreateImageView(device_, &view, nullptr, &map.view) != VK_SUCCESS) {
            return false;
        }
        VkFramebufferCreateInfo fb{};
        fb.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
        fb.renderPass = shadow_pass_;
        fb.attachmentCount = 1;
        fb.pAttachments = &map.view;
        fb.width = shadow_map_size_;
        fb.height = shadow_map_size_;
        fb.layers = 1;
        if (vkCreateFramebuffer(device_, &fb, nullptr, &map.framebuffer) !=
            VK_SUCCESS) {
            return false;
        }
        const std::string name = "r3d shadow map slot " + std::to_string(slot);
        name_object(VK_OBJECT_TYPE_IMAGE,
                    reinterpret_cast<std::uint64_t>(map.image), name.c_str());
    }

    // The caster pipeline: position-only vertices, depth only, no fragment
    // stage, its own layout (a 96-byte vertex push, no sets). Culling is OFF:
    // the light's basis is built for coverage, not handedness, so back-face
    // culling could drop the very faces that matter; a constant + slope
    // depth bias takes the acne cure instead.
    VkPushConstantRange push_range{};
    push_range.stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
    push_range.size = static_cast<uint32_t>(sizeof(r3d::detail::ShadowPush));
    VkPipelineLayoutCreateInfo layout_info{};
    layout_info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    layout_info.pushConstantRangeCount = 1;
    layout_info.pPushConstantRanges = &push_range;
    if (vkCreatePipelineLayout(device_, &layout_info, nullptr,
                               &shadow_pipeline_layout_) != VK_SUCCESS) {
        return false;
    }

    if (!create_shadow_pipeline(MeshFormat::generic)) {
        return false;
    }
    // Defer the packed pipeline until a frame actually contains a packed
    // caster. Besides avoiding an unused compile in the common shadows-off
    // path, this keeps the old-AMD packed-shadow compiler fault found during
    // live verification out of ordinary renderer startup. A failed attempt
    // still disables only packed shadows, never the generic path.

    // One-time: every map starts UNDEFINED, but the scene sets promise
    // READ_ONLY, and a frame that records no shadow pass must still leave a
    // samplable image. A single barrier submit (the texture upload's
    // synchronous pattern) moves them all there once.
    VkCommandBufferAllocateInfo cmd_info{};
    cmd_info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    cmd_info.commandPool = upload_pool_;
    cmd_info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cmd_info.commandBufferCount = 1;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkResult submit_err = vkAllocateCommandBuffers(device_, &cmd_info, &cmd);
    if (submit_err == VK_SUCCESS) {
        VkCommandBufferBeginInfo begin{};
        begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        submit_err = vkBeginCommandBuffer(cmd, &begin);
    }
    if (submit_err == VK_SUCCESS) {
        std::vector<VkImageMemoryBarrier> barriers(shadow_slots_.size());
        for (std::size_t i = 0; i < shadow_slots_.size(); ++i) {
            VkImageMemoryBarrier& b = barriers[i];
            b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            b.newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
            b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b.image = shadow_slots_[i].image;
            b.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
        }
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                             VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr,
                             0, nullptr, static_cast<uint32_t>(barriers.size()),
                             barriers.data());
        submit_err = vkEndCommandBuffer(cmd);
    }
    if (submit_err == VK_SUCCESS) {
        vkResetFences(device_, 1, &upload_fence_);
        VkSubmitInfo submit{};
        submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &cmd;
        submit_err = vkQueueSubmit(queue_, 1, &submit, upload_fence_);
    }
    if (submit_err == VK_SUCCESS) {
        submit_err = vkWaitForFences(device_, 1, &upload_fence_, VK_TRUE, UINT64_MAX);
    }
    if (cmd != VK_NULL_HANDLE) {
        vkFreeCommandBuffers(device_, upload_pool_, 1, &cmd);
    }
    if (submit_err != VK_SUCCESS) {
        ws::core::error("ui: r3d - shadow map layout transition failed ({})",
                        static_cast<int>(submit_err));
        return false;
    }
    return true;
}

bool Renderer2D::create_shadow_pipeline(MeshFormat format) {
    VkPipeline& target = format == MeshFormat::voxel ? pipeline_shadow_voxel_
                                                     : pipeline_shadow_;
    const spirv::ShaderWords vert_words = format == MeshFormat::voxel
        ? spirv::voxel_shadow_vert_words() : spirv::shadow_vert_words();
    std::uint64_t vert_raw = 0;
    const ws::core::Status module = gpu_->create_shader_module(
        vert_words.words, vert_words.count, &vert_raw);
    if (!module) {
        ws::core::error("ui: r3d - shadow vertex shader module failed: {}",
                        module.error().message);
        return false;
    }
    VkPipelineShaderStageCreateInfo stage{};
    stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stage.stage = VK_SHADER_STAGE_VERTEX_BIT;
    stage.module = gfx::handle_from_u64<VkShaderModule>(vert_raw);
    stage.pName = "main";
    VkVertexInputBindingDescription vertex_binding{};
    vertex_binding.stride = static_cast<uint32_t>(
        format == MeshFormat::voxel ? sizeof(r3d::VoxelVertex)
                                    : sizeof(r3d::Vertex3D));
    VkVertexInputAttributeDescription position = format == MeshFormat::voxel
        ? VkVertexInputAttributeDescription{
              0, 0, VK_FORMAT_R16G16B16A16_UINT, offsetof(r3d::VoxelVertex, pos)}
        : VkVertexInputAttributeDescription{
              0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(r3d::Vertex3D, pos)};
    VkPipelineVertexInputStateCreateInfo vertex_input{};
    vertex_input.sType =
        VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vertex_input.vertexBindingDescriptionCount = 1;
    vertex_input.pVertexBindingDescriptions = &vertex_binding;
    vertex_input.vertexAttributeDescriptionCount = 1;
    vertex_input.pVertexAttributeDescriptions = &position;
    VkPipelineInputAssemblyStateCreateInfo input_assembly{};
    input_assembly.sType =
        VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    input_assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo viewport_state{};
    viewport_state.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewport_state.viewportCount = 1;
    viewport_state.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo raster{};
    raster.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    raster.polygonMode = VK_POLYGON_MODE_FILL;
    raster.cullMode = VK_CULL_MODE_NONE;
    raster.depthBiasEnable = VK_TRUE;
    raster.depthBiasConstantFactor = 1.25f;
    raster.depthBiasSlopeFactor = 1.75f;
    raster.lineWidth = 1.0f;
    VkPipelineDepthStencilStateCreateInfo depth_state{};
    depth_state.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    depth_state.depthTestEnable = VK_TRUE;
    depth_state.depthWriteEnable = VK_TRUE;
    depth_state.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
    VkPipelineMultisampleStateCreateInfo multisample{};
    multisample.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendStateCreateInfo blend{};
    blend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    VkDynamicState dynamic_states[2] = {VK_DYNAMIC_STATE_VIEWPORT,
                                        VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic{};
    dynamic.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dynamic.dynamicStateCount = 2;
    dynamic.pDynamicStates = dynamic_states;
    VkGraphicsPipelineCreateInfo pipeline_info{};
    pipeline_info.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    pipeline_info.stageCount = 1;
    pipeline_info.pStages = &stage;
    pipeline_info.pVertexInputState = &vertex_input;
    pipeline_info.pInputAssemblyState = &input_assembly;
    pipeline_info.pViewportState = &viewport_state;
    pipeline_info.pRasterizationState = &raster;
    pipeline_info.pMultisampleState = &multisample;
    pipeline_info.pDepthStencilState = &depth_state;
    pipeline_info.pColorBlendState = &blend;
    pipeline_info.pDynamicState = &dynamic;
    pipeline_info.layout = shadow_pipeline_layout_;
    pipeline_info.renderPass = shadow_pass_;
    const VkResult err = vkCreateGraphicsPipelines(
        device_, pipeline_cache_, 1, &pipeline_info, nullptr, &target);
    gpu_->destroy_shader_module(vert_raw);
    if (err != VK_SUCCESS) {
        target = VK_NULL_HANDLE;
        ws::core::error("ui: r3d - {} shadow pipeline creation failed ({})",
                        format == MeshFormat::voxel ? "voxel" : "generic",
                        static_cast<int>(err));
        return false;
    }
    name_object(VK_OBJECT_TYPE_PIPELINE, reinterpret_cast<std::uint64_t>(target),
                format == MeshFormat::voxel ? "r3d voxel shadow pipeline"
                                            : "r3d shadow pipeline");
    return true;
}

void Renderer2D::destroy_shadow_resources() {
    // Null-tolerant: create_shadow_resources calls this (through
    // destroy_mesh_resources) on its own partial failures; the caller has
    // already idled the device.
    if (pipeline_shadow_ != VK_NULL_HANDLE) {
        vkDestroyPipeline(device_, pipeline_shadow_, nullptr);
        pipeline_shadow_ = VK_NULL_HANDLE;
    }
    if (pipeline_shadow_voxel_ != VK_NULL_HANDLE) {
        vkDestroyPipeline(device_, pipeline_shadow_voxel_, nullptr);
        pipeline_shadow_voxel_ = VK_NULL_HANDLE;
    }
    voxel_shadow_pipeline_attempted_ = false;
    if (shadow_pipeline_layout_ != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(device_, shadow_pipeline_layout_, nullptr);
        shadow_pipeline_layout_ = VK_NULL_HANDLE;
    }
    for (ShadowSlot& map : shadow_slots_) {
        if (map.framebuffer != VK_NULL_HANDLE) {
            vkDestroyFramebuffer(device_, map.framebuffer, nullptr);
        }
        if (map.view != VK_NULL_HANDLE) {
            vkDestroyImageView(device_, map.view, nullptr);
        }
        if (map.image != VK_NULL_HANDLE) {
            gpu_->destroy_image(gfx::handle_to_u64(map.image), map.allocation);
        }
    }
    shadow_slots_.clear();
    shadow_fits_ = {};
    if (shadow_pass_ != VK_NULL_HANDLE) {
        vkDestroyRenderPass(device_, shadow_pass_, nullptr);
        shadow_pass_ = VK_NULL_HANDLE;
    }
    if (shadow_sampler_ != VK_NULL_HANDLE) {
        vkDestroySampler(device_, shadow_sampler_, nullptr);
        shadow_sampler_ = VK_NULL_HANDLE;
    }
    shadow_format_ = VK_FORMAT_UNDEFINED;
}

void Renderer2D::record_shadow_pass(VkCommandBuffer cmd, uint32_t frame_slot) {
    if (frame_slot >= shadow_fits_.size()) {
        return;
    }
    shadow_fits_[frame_slot] = {};  // no map this frame unless proven below
    if (!light_.cast_shadows || mesh_commands_.empty() ||
        frame_slot >= shadow_slots_.size()) {
        return;
    }
    if (pipeline_shadow_voxel_ == VK_NULL_HANDLE &&
        !voxel_shadow_pipeline_attempted_ &&
        shadow_pipeline_layout_ != VK_NULL_HANDLE) {
        const auto packed_caster = [](const MeshCommand& m) {
            return m.format == MeshFormat::voxel && m.casts_shadow &&
                   m.gpu_buffer != 0 && m.index_count != 0;
        };
        if (std::any_of(mesh_commands_.begin(), mesh_commands_.end(),
                        packed_caster)) {
            // One attempt per resource lifetime: a recoverable compilation
            // failure must not add a pipeline compile to every later frame.
            voxel_shadow_pipeline_attempted_ = true;
            (void)create_shadow_pipeline(MeshFormat::voxel);
        }
    }
    if (pipeline_shadow_ == VK_NULL_HANDLE &&
        pipeline_shadow_voxel_ == VK_NULL_HANDLE) {
        return;
    }

    // The casters set the map's x/y extent, casters + receivers its depth.
    std::vector<r3d::detail::BoundSphere> casters;
    std::vector<r3d::detail::BoundSphere> receivers;
    for (const MeshCommand& m : mesh_commands_) {
        if (m.gpu_buffer == 0 || m.index_count == 0) {
            continue;
        }
        r3d::detail::BoundSphere local;
        for (int i = 0; i < 3; ++i) {
            local.center[i] = m.bound_center[i];
        }
        local.radius = m.bound_radius;
        const r3d::detail::BoundSphere world =
            r3d::detail::world_bound(local, m.transform);
        if (m.casts_shadow &&
            (m.format == MeshFormat::voxel ? pipeline_shadow_voxel_
                                           : pipeline_shadow_) != VK_NULL_HANDLE) {
            casters.push_back(world);
        }
        if (m.receives_shadow) {
            receivers.push_back(world);
        }
    }
    const r3d::detail::ShadowFit fit = r3d::detail::fit_shadow_map(
        light_.dir, casters.data(), casters.size(), receivers.data(),
        receivers.size(), shadow_map_size_);
    if (!fit.valid) {
        return;  // nothing casts: the scene block says "no map"
    }

    VkClearValue clear{};
    clear.depthStencil = {1.0f, 0};
    VkRenderPassBeginInfo begin{};
    begin.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    begin.renderPass = shadow_pass_;
    begin.framebuffer = shadow_slots_[frame_slot].framebuffer;
    begin.renderArea.extent = {shadow_map_size_, shadow_map_size_};
    begin.clearValueCount = 1;
    begin.pClearValues = &clear;
    vkCmdBeginRenderPass(cmd, &begin, VK_SUBPASS_CONTENTS_INLINE);
    VkViewport viewport{};
    viewport.width = static_cast<float>(shadow_map_size_);
    viewport.height = static_cast<float>(shadow_map_size_);
    viewport.maxDepth = 1.0f;
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    const VkRect2D scissor{{0, 0}, {shadow_map_size_, shadow_map_size_}};
    vkCmdSetScissor(cmd, 0, 1, &scissor);

    VkPipeline bound_shadow = VK_NULL_HANDLE;
    for (const MeshCommand& m : mesh_commands_) {
        if (!m.casts_shadow || m.gpu_buffer == 0 || m.index_count == 0) {
            continue;
        }
        const VkPipeline pipeline = m.format == MeshFormat::voxel
            ? pipeline_shadow_voxel_ : pipeline_shadow_;
        if (pipeline == VK_NULL_HANDLE) {
            continue;
        }
        if (pipeline != bound_shadow) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
            bound_shadow = pipeline;
        }
        r3d::detail::ShadowPush push{};
        std::memcpy(push.light_vp, fit.view_proj, sizeof push.light_vp);
        const r3d::detail::Quat rotation = r3d::detail::model_quaternion(m.transform);
        push.rotation[0] = rotation.x;
        push.rotation[1] = rotation.y;
        push.rotation[2] = rotation.z;
        push.rotation[3] = rotation.w;
        for (int k = 0; k < 3; ++k) {
            push.translation_scale[k] = m.transform.translation[k];
        }
        push.translation_scale[3] = m.transform.scale;
        vkCmdPushConstants(cmd, shadow_pipeline_layout_, VK_SHADER_STAGE_VERTEX_BIT,
                           0, static_cast<uint32_t>(sizeof push), &push);
        const VkBuffer buffer = gfx::handle_from_u64<VkBuffer>(m.gpu_buffer);
        vkCmdBindVertexBuffers(cmd, 0, 1, &buffer, &m.gpu_vertex_offset);
        vkCmdBindIndexBuffer(cmd, buffer, m.gpu_index_offset, VK_INDEX_TYPE_UINT32);
        vkCmdDrawIndexed(cmd, m.index_count, 1, 0, 0, 0);
    }
    vkCmdEndRenderPass(cmd);
    shadow_fits_[frame_slot] = fit;  // the flush tells the shader a map is live
}

bool Renderer2D::upload_mesh(MeshEntry& entry) {
    // Both strides keep the immediately-following u32 index run 4-aligned.
    // The staging ring submits on the render queue; later draws are ordered
    // after these copies without a CPU wait for GPU completion.
    if (mesh_uploads_before_test_failure_ == 0) return false;
    if (mesh_uploads_before_test_failure_ != UINT32_MAX) {
        --mesh_uploads_before_test_failure_;
    }
    const bool voxel = entry.format == MeshFormat::voxel;
    const std::size_t vertex_count = voxel ? entry.voxel_vertices.size()
                                           : entry.vertices.size();
    const void* vertex_data = voxel
        ? static_cast<const void*>(entry.voxel_vertices.data())
        : static_cast<const void*>(entry.vertices.data());
    const std::size_t vertex_bytes = vertex_count *
        (voxel ? sizeof(r3d::VoxelVertex) : sizeof(r3d::Vertex3D));
    const std::size_t index_bytes = entry.indices.size() * sizeof(std::uint32_t);
    const void* parts[] = {vertex_data, entry.indices.data()};
    const std::uint64_t sizes[] = {vertex_bytes, index_bytes};
    gfx::BufferAllocation allocation{};
    const ws::core::Status uploaded = mesh_arena_.write(parts, sizes, 2, allocation);
    if (!uploaded) {
        ws::core::error("ui: r3d - mesh upload failed ({} vertices, "
                        "{} indices): {}",
                        vertex_count, entry.indices.size(),
                        uploaded.error().message);
        return false;
    }
    entry.gpu_buffer = allocation.buffer;
    entry.gpu_allocation = allocation.id;
    entry.gpu_vertex_offset = allocation.offset;
    entry.gpu_index_offset = allocation.offset + vertex_bytes;
    return true;
}

void Renderer2D::compact_mesh_storage_for_test() {
    // Relocating a retired-but-still-recorded range would lose its stable ID;
    // wait until the ordinary allocation retire queue has drained completely.
    if (!mesh_retire_queue_.empty()) return;
    const ws::core::Status compacted = mesh_arena_.compact(
        mesh_relocation_scratch_, mesh_buffer_retire_scratch_);
    if (!compacted) {
        ws::core::error("ui: r3d - mesh compaction failed: {}",
                        compacted.error().message);
        return;
    }
    for (const gfx::BufferRelocation& move : mesh_relocation_scratch_) {
        for (MeshEntry& entry : meshes_) {
            if (entry.gpu_allocation != move.id) continue;
            entry.gpu_buffer = move.allocation.buffer;
            entry.gpu_index_offset = move.allocation.offset +
                                     (entry.gpu_index_offset - entry.gpu_vertex_offset);
            entry.gpu_vertex_offset = move.allocation.offset;
            break;
        }
    }
    for (const std::uint64_t buffer : mesh_buffer_retire_scratch_) {
        mesh_buffer_retire_queue_.push_back(
            {buffer, frame_index_ + kMaxFramesInFlight + 1});
    }
}

void Renderer2D::free_retired_meshes() {
    bool released = false;
    for (auto it = mesh_retire_queue_.begin(); it != mesh_retire_queue_.end();) {
        if (frame_index_ < it->free_at) {
            ++it;
            continue;
        }
        (void)mesh_arena_.release(it->allocation);
        it = mesh_retire_queue_.erase(it);
        released = true;
    }
    for (auto it = mesh_buffer_retire_queue_.begin();
         it != mesh_buffer_retire_queue_.end();) {
        if (frame_index_ < it->free_at) {
            ++it;
            continue;
        }
        (void)mesh_arena_.reclaim_retired_buffer(it->buffer);
        it = mesh_buffer_retire_queue_.erase(it);
    }
    // Compaction is retirement-driven, not an idle-world scan over every mesh.
    if (released && mesh_retire_queue_.empty()) compact_mesh_storage_for_test();
}

bool Renderer2D::upload_texture(const void* pixels, uint32_t width,
                                uint32_t height, Texture* out) {
    // Bindless tier: ids index the shader's fixed 1024-slot table, so the
    // registry cannot outgrow it. Refuse the load rather than hand out an
    // id the table cannot hold - the caller's failed-load contract is
    // white (id 0), so new textures degrade, never break. A FREED row
    // never counts against the cap: reusing one leaves the registry's
    // size - and the slot's table index - untouched, so destroy/load
    // cycles keep working at the cap. The chunked tier has no such
    // limit: its tables are per-chunk and grow with the chunks.
    if (tier_.bindless && free_slots_.empty() &&
        textures_.size() >= batch::kMaxBindlessTextures) {
        if (!table_full_warned_) {
            table_full_warned_ = true;
            ws::core::warn("ui: r2d texture table full ({} textures) - "
                           "further loads render white",
                           batch::kMaxBindlessTextures);
        }
        return false;
    }

    const VkDeviceSize size =
        static_cast<VkDeviceSize>(width) * height * 4;  // R8G8B8A8, 4 B/px

    // The full mip chain: floor(log2(max(w, h))) + 1 levels - bit_width
    // IS that, for integers (2048 -> 12, 3x5 -> 3, 1x1 -> 1). Level 0
    // takes the upload copy; each later level is blitted down from the
    // one before it, so a sprite drawn smaller than its bitmap samples
    // a pre-filtered mip. The 1x1 white lands at exactly 1 level and
    // skips the cascade.
    // bit_width answers int; the mip count is uint32_t - cast at the
    // source so the narrowing is explicit (MSVC /W4 C4245/C4244 class).
    const uint32_t mip_levels = static_cast<uint32_t>(
        std::bit_width(std::max(width, height)));

    TextureEntry entry{};
    gfx::ImageOut image{};
    const ws::core::Status image_created = gpu_->create_image(
        {width, height, VK_FORMAT_R8G8B8A8_UNORM,
         VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
             VK_IMAGE_USAGE_SAMPLED_BIT,
         mip_levels},
        image);
    if (!image_created) {
        ws::core::error("ui: r2d - texture image create failed ({}x{}): {}",
                        width, height, image_created.error().message);
        return false;
    }
    entry.image = gfx::handle_from_u64<VkImage>(image.image);
    entry.allocation = image.allocation;
    VkImageViewCreateInfo view_info{};
    view_info.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    view_info.image = entry.image;
    view_info.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view_info.format = VK_FORMAT_R8G8B8A8_UNORM;
    view_info.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    view_info.subresourceRange.levelCount = mip_levels;
    view_info.subresourceRange.layerCount = 1;
    if (vkCreateImageView(device_, &view_info, nullptr, &entry.view) !=
        VK_SUCCESS) {
        ws::core::error("ui: r2d - vkCreateImageView failed ({}x{})", width,
                        height);
        gpu_->destroy_image(gfx::handle_to_u64(entry.image), entry.allocation);
        return false;
    }

    gfx::BufferOut staging_out{};
    const ws::core::Status staging_created = gpu_->create_buffer(
        {static_cast<std::uint64_t>(size), VK_BUFFER_USAGE_TRANSFER_SRC_BIT},
        staging_out);
    if (!staging_created) {
        ws::core::error("ui: r2d - staging buffer allocation failed: {}",
                        staging_created.error().message);
        vkDestroyImageView(device_, entry.view, nullptr);
        gpu_->destroy_image(gfx::handle_to_u64(entry.image), entry.allocation);
        return false;
    }
    const VkBuffer staging = gfx::handle_from_u64<VkBuffer>(staging_out.buffer);
    std::memcpy(staging_out.mapped, pixels,
                static_cast<std::size_t>(size));
    gpu_->flush_buffer(staging_out.allocation, 0,
                       static_cast<std::uint64_t>(size));

    // One-off submit on the graphics queue - textures load at load
    // granularity, so the synchronous fence wait is fine.
    VkCommandBufferAllocateInfo cmd_info{};
    cmd_info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    cmd_info.commandPool = upload_pool_;
    cmd_info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cmd_info.commandBufferCount = 1;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkResult err = vkAllocateCommandBuffers(device_, &cmd_info, &cmd);
    if (err == VK_SUCCESS) {
        VkCommandBufferBeginInfo begin_info{};
        begin_info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        begin_info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        err = vkBeginCommandBuffer(cmd, &begin_info);
    }
    if (err == VK_SUCCESS) {
        // The whole chain starts life undefined, so the head barrier
        // covers every level; the copy writes level 0 and the cascade
        // below fills the rest.
        VkImageMemoryBarrier to_dst{};
        to_dst.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        to_dst.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        to_dst.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        to_dst.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        to_dst.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        to_dst.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        to_dst.image = entry.image;
        to_dst.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        to_dst.subresourceRange.levelCount = mip_levels;
        to_dst.subresourceRange.layerCount = 1;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                             VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                             nullptr, 1, &to_dst);

        VkBufferImageCopy region{};
        region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        region.imageSubresource.layerCount = 1;
        region.imageExtent.width = width;
        region.imageExtent.height = height;
        region.imageExtent.depth = 1;
        vkCmdCopyBufferToImage(cmd, staging, entry.image,
                               VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                               &region);

        // The cascade: level `level` blits down into level+1. A source
        // level flips to transfer-src for the blit that reads it, then
        // retires straight to sampled - it is done, nothing touches it
        // again. The LAST level never sources a blit: it stays a
        // transfer target and rides to_sampled below, which therefore
        // covers exactly one level either way - at 1 level the plain
        // single-mip path, unchanged.
        for (uint32_t level = 0; level + 1 < mip_levels; ++level) {
            VkImageMemoryBarrier to_src{};
            to_src.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            to_src.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            to_src.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            to_src.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            to_src.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            to_src.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            to_src.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            to_src.image = entry.image;
            to_src.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            to_src.subresourceRange.baseMipLevel = level;
            to_src.subresourceRange.levelCount = 1;
            to_src.subresourceRange.layerCount = 1;
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                 VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
                                 nullptr, 0, nullptr, 1, &to_src);

            // Halve each axis per level, floored at 1: a non-square
            // image keeps producing real extents down to the 1x1 tail.
            const uint32_t src_w = std::max(1u, width >> level);
            const uint32_t src_h = std::max(1u, height >> level);
            const uint32_t dst_w = std::max(1u, width >> (level + 1));
            const uint32_t dst_h = std::max(1u, height >> (level + 1));
            VkImageBlit blit{};
            blit.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            blit.srcSubresource.mipLevel = level;
            blit.srcSubresource.layerCount = 1;
            blit.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            blit.dstSubresource.mipLevel = level + 1;
            blit.dstSubresource.layerCount = 1;
            blit.srcOffsets[1].x = static_cast<int32_t>(src_w);
            blit.srcOffsets[1].y = static_cast<int32_t>(src_h);
            blit.srcOffsets[1].z = 1;
            blit.dstOffsets[1].x = static_cast<int32_t>(dst_w);
            blit.dstOffsets[1].y = static_cast<int32_t>(dst_h);
            blit.dstOffsets[1].z = 1;
            vkCmdBlitImage(cmd, entry.image,
                           VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, entry.image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit,
                           VK_FILTER_LINEAR);

            VkImageMemoryBarrier retired{};
            retired.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            retired.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            retired.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            retired.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            retired.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            retired.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            retired.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            retired.image = entry.image;
            retired.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            retired.subresourceRange.baseMipLevel = level;
            retired.subresourceRange.levelCount = 1;
            retired.subresourceRange.layerCount = 1;
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                 VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0,
                                 nullptr, 0, nullptr, 1, &retired);
        }

        VkImageMemoryBarrier to_sampled{};
        to_sampled.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        to_sampled.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        to_sampled.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        to_sampled.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        to_sampled.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        to_sampled.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        to_sampled.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        to_sampled.image = entry.image;
        to_sampled.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        to_sampled.subresourceRange.baseMipLevel = mip_levels - 1;
        to_sampled.subresourceRange.levelCount = 1;
        to_sampled.subresourceRange.layerCount = 1;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0,
                             nullptr, 0, nullptr, 1, &to_sampled);
        err = vkEndCommandBuffer(cmd);
    }
    if (err == VK_SUCCESS) {
        vkResetFences(device_, 1, &upload_fence_);  // from the previous upload
        VkSubmitInfo submit{};
        submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &cmd;
        err = vkQueueSubmit(queue_, 1, &submit, upload_fence_);
    }
    if (err == VK_SUCCESS) {
        err = vkWaitForFences(device_, 1, &upload_fence_, VK_TRUE, UINT64_MAX);
    }
    if (cmd != VK_NULL_HANDLE) {
        vkFreeCommandBuffers(device_, upload_pool_, 1, &cmd);
    }
    gpu_->destroy_buffer(staging_out.buffer, staging_out.allocation);
    if (err != VK_SUCCESS) {
        ws::core::error("ui: r2d - texture upload failed (VkResult {})",
                        static_cast<int>(err));
        vkDestroyImageView(device_, entry.view, nullptr);
        gpu_->destroy_image(gfx::handle_to_u64(entry.image), entry.allocation);
        return false;
    }

    // Registry placement: a freed row is reused (destroy_texture bumped
    // its generation at retire time, so the old handles are already dead
    // and the new tenant's id packs the bumped count); the registry only
    // grows when no row is free. [0] is white - init uploads it first,
    // so a fresh row's id starts at slot 1, generation 0.
    uint32_t slot = 0;
    if (!free_slots_.empty()) {
        slot = free_slots_.back();
        free_slots_.pop_back();
        entry.generation = textures_[slot].generation;
        textures_[slot] = entry;
    } else {
        slot = static_cast<uint32_t>(textures_.size());
        entry.generation = 0;
        textures_.push_back(entry);
    }
    const uint32_t id = (entry.generation << kGenShift) | slot;
    if (out != nullptr) {
        *out = Texture{id};
    }
    // Bindless tier: queue the table write. With update-after-bind it can
    // land in every frame slot right now, even mid-frame (that IS the
    // feature); without it each slot takes its writes at its idle flush,
    // so a load mid-run renders white for at most a couple of frames per
    // slot. Before the tables exist (init's own white upload), the
    // pending queue is the only option - create_frame_resources drains
    // it once they are up.
    if (tier_.bindless) {
        queue_table_write(slot);
        if (tier_.update_after_bind && !table_sets_.empty()) {
            for (uint32_t i = 0; i < kMaxFramesInFlight; ++i) {
                apply_pending_table_writes(i);
            }
        }
    }
    return true;
}

void Renderer2D::write_chunk_set(VkDescriptorSet set,
                                 const batch::Chunk& chunk) {
    if (chunk.texture_count == 0) {
        // A rounded-only chunk never assigns a slot (push_rounded_quad
        // takes none) - and never write 0 descriptors.
        return;
    }
    VkDescriptorImageInfo infos[batch::kMaxTexturesPerChunk];
    for (uint32_t i = 0; i < chunk.texture_count; ++i) {
        infos[i].sampler = sampler_;
        infos[i].imageView = textures_[chunk.texture_ids[i]].view;
        infos[i].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    }
    VkWriteDescriptorSet write{};
    write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    write.dstSet = set;
    write.dstBinding = 0;
    write.dstArrayElement = 0;
    write.descriptorCount = chunk.texture_count;
    write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    write.pImageInfo = infos;
    vkUpdateDescriptorSets(device_, 1, &write, 0, nullptr);
}

void Renderer2D::collect_gpu_timing(uint32_t frame_slot) {
    if (gpu_timestamp_pool_ == VK_NULL_HANDLE ||
        frame_slot >= kMaxFramesInFlight ||
        !gpu_timestamp_pending_[frame_slot]) {
        return;
    }

    const std::uint32_t first_query = frame_slot * 2u;
    std::uint64_t timestamps[2] = {};
    const VkResult result = vkGetQueryPoolResults(
        device_, gpu_timestamp_pool_, first_query, 2u, sizeof(timestamps),
        timestamps, sizeof(std::uint64_t), VK_QUERY_RESULT_64_BIT);
    if (result == VK_SUCCESS) {
        const std::uint64_t mask =
            timestamp_valid_bits_ >= 64u
                ? ~std::uint64_t(0)
                : ((std::uint64_t(1) << timestamp_valid_bits_) - 1u);
        const std::uint64_t ticks =
            (timestamps[1] - timestamps[0]) & mask;
        gpu_frame_ms_ = static_cast<float>(
            static_cast<double>(ticks) * timestamp_period_ns_ / 1'000'000.0);
        ++gpu_frame_serial_;
    } else {
        // The caller only collects after this frame slot's fence, so
        // VK_NOT_READY indicates a driver/query failure rather than normal
        // asynchronous behavior. Drop this sample and keep the next frame.
        ws::core::warn("ui: GPU timestamp query result unavailable ({})",
                       static_cast<int>(result));
    }
    gpu_timestamp_pending_[frame_slot] = false;
}

void Renderer2D::begin_gpu_timing(VkCommandBuffer cmd,
                                  uint32_t frame_slot) {
    if (gpu_timestamp_pool_ == VK_NULL_HANDLE ||
        frame_slot >= kMaxFramesInFlight) {
        return;
    }
    // acquire() has waited this slot's fence before exposing its command
    // buffer. The previous result is therefore readable without WAIT_BIT.
    collect_gpu_timing(frame_slot);
    const std::uint32_t first_query = frame_slot * 2u;
    vkCmdResetQueryPool(cmd, gpu_timestamp_pool_, first_query, 2u);
    vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                         gpu_timestamp_pool_, first_query);
    gpu_timestamp_recording_[frame_slot] = true;
}

void Renderer2D::end_gpu_timing(VkCommandBuffer cmd,
                                uint32_t frame_slot) {
    if (gpu_timestamp_pool_ == VK_NULL_HANDLE ||
        frame_slot >= kMaxFramesInFlight ||
        !gpu_timestamp_recording_[frame_slot]) {
        return;
    }
    const std::uint32_t end_query = frame_slot * 2u + 1u;
    vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                         gpu_timestamp_pool_, end_query);
    gpu_timestamp_recording_[frame_slot] = false;
    gpu_timestamp_pending_[frame_slot] = true;
}

void Renderer2D::flush(VkCommandBuffer cmd, uint32_t frame_slot,
                       float fb_width, float fb_height) {
    // The submission clock - and the retire drain - run before any early
    // return: every flush call is one submit (the shell submits right
    // after it, whatever the batch holds), and an empty frame must still
    // free textures whose retirement has come due, or a quiet stretch of
    // empty frames would hold their GPU memory past safety.
    ++frame_index_;
    free_retired_textures();
    free_retired_meshes();
    // A frame can be quads, meshes, or both: the mesh draws are woven
    // between the quad chunks (frame_end's mesh_chunk_marks_), so a frame
    // with only meshes has an empty batch and still draws. No mesh pipeline
    // (its creation failed, logged at init) = mesh draws are skipped.
    const bool has_quads = !batch_.empty();
    const auto mesh_pipeline_for = [&](const MeshCommand& m) {
        const VkPipeline depth = m.format == MeshFormat::voxel
            ? pipeline_voxel_ : pipeline_mesh_;
        const VkPipeline no_depth = m.format == MeshFormat::voxel
            ? pipeline_voxel_no_depth_write_ : pipeline_mesh_no_depth_write_;
        return m.depth_write ? depth
            : (no_depth != VK_NULL_HANDLE ? no_depth : depth);
    };
    bool has_meshes = false;
    for (const MeshCommand& m : mesh_commands_) {
        if (m.gpu_buffer != 0 && m.index_count != 0 &&
            mesh_pipeline_for(m) != VK_NULL_HANDLE) {
            has_meshes = true;
            break;
        }
    }
    if (pipeline_ == VK_NULL_HANDLE || (!has_quads && !has_meshes)) {
        return;
    }
    if (fb_width <= 0.0f || fb_height <= 0.0f) {
        return;  // nothing sane to draw into
    }

    // This frame slot's fence is waited before recording started
    // (render_frame), so its arenas, tables and chunk sets are safely
    // writable here - and grown here, when the frame outgrew them. Growth
    // failure keeps the old (smaller) buffer and drops the frame's draws:
    // never a silent partial memcpy, the error log already fired.
    FrameArena& arena = arenas_[frame_slot];
    const std::vector<batch::Vertex>& vertices = batch_.vertices();
    if (vertices.size() > arena.capacity) {
        if (!grow_vertex_arena(frame_slot, vertices.size())) {
            return;
        }
    }
    std::memcpy(arena.mapped, vertices.data(),
                vertices.size() * sizeof(batch::Vertex));
    // vma may hand back non-coherent memory: make the frame's writes
    // visible before the submit - only the written prefix, not the
    // arena's whole (much larger) capacity.
    if (!vertices.empty()) {
        gpu_->flush_buffer(arena.allocation, 0,
                           vertices.size() * sizeof(batch::Vertex));
    }

    // A full vertex arena is exactly capacity/4 quads; the index arena
    // grows in step so every chunk's pattern instance fits.
    IndexArena& indices = index_arenas_[frame_slot];
    const std::size_t quads = vertices.size() / 4;
    if (quads > indices.capacity) {
        if (!grow_index_arena(frame_slot, quads)) {
            return;
        }
    }

    // Chunk-local u16 pattern, written fresh every frame: quad q of chunk
    // c -> 4q + {0,1,2,2,3,0} at the chunk's own base. Chunks are
    // contiguous (start_chunk stamps the current vertex count), so
    // (vertex_offset / 4) * 6 is the chunk's first index and the write
    // regions never overlap. Per chunk, never one global fill: a
    // texture-table split can start a chunk at any quad index, so the
    // LOCAL quad number restarts per chunk - that is what keeps every
    // index inside the u16 space (kMaxQuadsPerChunk bounds quad_count).
    //
    // The pattern is a pure function of the chunk layout (each chunk's
    // vertex_offset + quad_count sequence), so a frame whose layout
    // matches what this slot's buffer already holds skips the rewrite -
    // and its visibility flush - whole. A steady UI re-records the same
    // chunk structure frame after frame (only vertex positions move),
    // which makes the skip the common case.
    bool layout_matches = indices.contents_valid;
    if (layout_matches &&
        (indices.layout.size() !=
             1 + 2 * std::size_t(batch_.chunk_count()) ||
         indices.layout[0] != batch_.chunk_count())) {
        layout_matches = false;
    }
    if (layout_matches) {
        for (uint32_t c = 0; c < batch_.chunk_count(); ++c) {
            const batch::Chunk& chunk = batch_.chunk(c);
            if (indices.layout[1 + 2 * std::size_t(c)] != chunk.vertex_offset ||
                indices.layout[2 + 2 * std::size_t(c)] != chunk.quad_count) {
                layout_matches = false;
                break;
            }
        }
    }
    if (!layout_matches) {
        for (uint32_t c = 0; c < batch_.chunk_count(); ++c) {
            const batch::Chunk& chunk = batch_.chunk(c);
            std::uint16_t* dst = indices.mapped +
                (static_cast<std::size_t>(chunk.vertex_offset) / 4) * 6;
            for (uint32_t q = 0; q < chunk.quad_count; ++q) {
                const std::uint16_t base = static_cast<std::uint16_t>(q * 4);
                dst[q * 6 + 0] = base + 0;  // TL
                dst[q * 6 + 1] = base + 1;  // TR
                dst[q * 6 + 2] = base + 2;  // BR
                dst[q * 6 + 3] = base + 2;  // BR
                dst[q * 6 + 4] = base + 3;  // BL
                dst[q * 6 + 5] = base + 0;  // TL
            }
        }
        indices.layout.assign(1 + 2 * std::size_t(batch_.chunk_count()), 0u);
        indices.layout[0] = batch_.chunk_count();
        for (uint32_t c = 0; c < batch_.chunk_count(); ++c) {
            const batch::Chunk& chunk = batch_.chunk(c);
            indices.layout[1 + 2 * std::size_t(c)] = chunk.vertex_offset;
            indices.layout[2 + 2 * std::size_t(c)] = chunk.quad_count;
        }
        indices.contents_valid = true;
        // Same non-coherent visibility contract as the vertex arena above,
        // again only over the written prefix.
        if (quads > 0) {
            gpu_->flush_buffer(indices.allocation, 0,
                               quads * 6 * sizeof(std::uint16_t));
        }
    }

    // The viewport is pipeline-independent dynamic state: set once. The
    // vertex/index binds are NOT shared any more - the quad chunks draw from
    // the frame arenas, each mesh from its own buffer - so a `geometry`
    // tracker rebinds on change (below).
    const VkDeviceSize offset = 0;
    VkViewport viewport{};
    viewport.width = fb_width;
    viewport.height = fb_height;
    viewport.maxDepth = 1.0f;
    vkCmdSetViewport(cmd, 0, 1, &viewport);

    const std::uint32_t chunk_count = batch_.chunk_count();

    // A mesh draw's texture slot. A slot past the registry (a handle that
    // slipped through headless-synthetic ids) falls back to white; stale
    // generations were already cleared to white at record time.
    const auto mesh_texture_slot = [this](const MeshCommand& m) {
        const std::uint32_t slot = m.texture.id & kSlotMask;
        return slot < textures_.size() ? slot : 0u;
    };

    // Chunked tier: every mesh draw needs a 32-slot table whose entry 0 is
    // ITS texture. One set per DISTINCT slot (untextured draws all share
    // white's), taken from the same per-frame-slot pool as the chunks' sets
    // - indices [chunk_count, chunk_count + distinct) - so grow first, as
    // the chunk path always has: a mid-loop growth would leave a partial
    // frame.
    std::vector<std::uint32_t> mesh_set_slots;  // distinct texture slots
    std::vector<std::uint32_t> mesh_set_of;     // per mesh command
    if (has_meshes && !tier_.bindless) {
        mesh_set_of.reserve(mesh_commands_.size());
        for (const MeshCommand& m : mesh_commands_) {
            const std::uint32_t slot = mesh_texture_slot(m);
            auto found =
                std::find(mesh_set_slots.begin(), mesh_set_slots.end(), slot);
            if (found == mesh_set_slots.end()) {
                mesh_set_slots.push_back(slot);
                found = mesh_set_slots.end() - 1;
            }
            mesh_set_of.push_back(
                static_cast<std::uint32_t>(found - mesh_set_slots.begin()));
        }
    }

    // Descriptor side, per tier - both are idle right now. Bindless: this
    // slot takes any pending table writes, then the ONE global table set
    // binds for the whole frame (tex_index already carries global ids).
    // Chunked: grow the slot's chunk sets first so every chunk (and mesh
    // table) below has its own set.
    bool table_bound_for_quads = false;  // bindless: pipeline_layout_'s bind
    if (tier_.bindless) {
        apply_pending_table_writes(frame_slot);
        if (has_quads) {
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                    pipeline_layout_, 0, 1,
                                    &table_sets_[frame_slot], 0, nullptr);
            table_bound_for_quads = true;
        }
    } else {
        const std::uint32_t needed =
            chunk_count + static_cast<std::uint32_t>(mesh_set_slots.size());
        if (needed > chunk_sets_[frame_slot].capacity &&
            !grow_chunk_sets(frame_slot, needed)) {
            return;
        }
        for (std::uint32_t i = 0; i < mesh_set_slots.size(); ++i) {
            batch::Chunk table{};
            table.texture_ids[0] = mesh_set_slots[i];
            table.texture_count = 1;
            write_chunk_set(chunk_sets_[frame_slot].sets[chunk_count + i],
                            table);
        }
    }

    // The frame's one light: this slot's scene block, rewritten here (its
    // fence was waited) before any mesh draw reads it.
    if (has_meshes) {
        SceneSlot& scene = scene_slots_[frame_slot];
        const r3d::detail::SceneBlock block = r3d::detail::make_scene_block(
            light_, point_lights_.data(), point_lights_.size(),
            &shadow_fits_[frame_slot]);
        std::memcpy(scene.mapped, &block, sizeof block);
        gpu_->flush_buffer(scene.allocation, 0, sizeof block);
    }

    enum class Geometry { none, quads, mesh };
    Geometry geometry = Geometry::none;
    bool mesh_layout_bound = false;  // sets 0+1 bound through the mesh layout
    VkPipeline bound = VK_NULL_HANDLE;  // nothing bound when recording starts

    // One mesh draw. Pipeline layouts differ in their push ranges, so the
    // sets are NOT compatible across the two layouts: the mesh path binds
    // its own sets under its own layout, and the quad path re-establishes
    // its bindings afterwards (table_bound_for_quads / the per-chunk bind).
    std::uint32_t vp_epoch = 0;  // 0 = no cached matrix yet
    batch::Mat4 mesh_vp{};
    const auto draw_mesh_command = [&](std::size_t i) {
        const MeshCommand& m = mesh_commands_[i];
        if (m.gpu_buffer == 0 || m.index_count == 0) {
            return;  // nothing to draw (headless-built, or an empty mesh)
        }
        const VkRect2D scissor = clip_scissor(m.clip, fb_width, fb_height);
        if (scissor.extent.width == 0 || scissor.extent.height == 0) {
            return;  // the clip emptied out: nowhere to land
        }
        if (m.camera_epoch == 0 || m.camera_epoch > frame_cameras_.size()) {
            return;  // never recorded outside a block; a guard, not a path
        }
        const VkPipeline mesh_pipeline = mesh_pipeline_for(m);
        if (mesh_pipeline == VK_NULL_HANDLE) return;
        if (mesh_pipeline != bound) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                              mesh_pipeline);
            bound = mesh_pipeline;
        }
        vkCmdSetScissor(cmd, 0, 1, &scissor);

        const VkDescriptorSet scene_set = scene_slots_[frame_slot].set;
        const VkDescriptorSet texture_set =
            tier_.bindless
                ? table_sets_[frame_slot]
                : chunk_sets_[frame_slot].sets[chunk_count + mesh_set_of[i]];
        if (!mesh_layout_bound) {
            const VkDescriptorSet sets[2] = {texture_set, scene_set};
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                    mesh_pipeline_layout_, 0, 2, sets, 0,
                                    nullptr);
            mesh_layout_bound = true;
        } else if (!tier_.bindless) {
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                    mesh_pipeline_layout_, 0, 1, &texture_set,
                                    0, nullptr);
        }

        if (m.camera_epoch != vp_epoch) {
            mesh_vp = batch::camera_vp3d(
                frame_cameras_[m.camera_epoch - 1].camera3d, fb_width_,
                fb_height_);
            vp_epoch = m.camera_epoch;
        }
        r3d::detail::MeshPush push{};
        std::memcpy(push.vp, mesh_vp.m, sizeof push.vp);
        const r3d::detail::Quat rotation =
            r3d::detail::model_quaternion(m.transform);
        push.rotation[0] = rotation.x;
        push.rotation[1] = rotation.y;
        push.rotation[2] = rotation.z;
        push.rotation[3] = rotation.w;
        for (int k = 0; k < 3; ++k) {
            push.translation_scale[k] = m.transform.translation[k];
        }
        push.translation_scale[3] = m.transform.scale;
        push.tint = r3d::detail::pack_tint(m.tint);
        push.tex_slot = tier_.bindless ? mesh_texture_slot(m) : 0u;
        push.surface = m.format == MeshFormat::voxel
            ? r3d::detail::pack_surface(m.specular, m.shininess, m.voxel_atlas)
            : r3d::detail::pack_surface(m.specular, m.shininess);
        push.flags = m.receives_shadow ? r3d::detail::kMeshFlagReceivesShadow : 0u;
        push.flags |= r3d::detail::pack_voxel_atlas_flags(m.voxel_atlas);
        // The block's camera position, for the highlight's view vector.
        const Camera3D& camera = frame_cameras_[m.camera_epoch - 1].camera3d;
        for (int k = 0; k < 3; ++k) {
            push.eye[k] = camera.eye[k];
        }
        vkCmdPushConstants(
            cmd, mesh_pipeline_layout_,
            VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
            static_cast<uint32_t>(sizeof push), &push);

        const VkBuffer buffer = gfx::handle_from_u64<VkBuffer>(m.gpu_buffer);
        vkCmdBindVertexBuffers(cmd, 0, 1, &buffer, &m.gpu_vertex_offset);
        vkCmdBindIndexBuffer(cmd, buffer, m.gpu_index_offset,
                             VK_INDEX_TYPE_UINT32);
        geometry = Geometry::mesh;
        vkCmdDrawIndexed(cmd, m.index_count, 1, 0, 0, 0);
        table_bound_for_quads = false;
    };

    std::size_t next_mesh = 0;
    // c == chunk_count is the tail pass: the meshes that sort after the last
    // quad chunk (or every mesh, in a frame with no quads).
    for (uint32_t c = 0; c <= chunk_count; ++c) {
        // The meshes woven before chunk c (marks are non-decreasing).
        while (has_meshes && next_mesh < mesh_commands_.size() &&
               mesh_chunk_marks_[next_mesh] <= c) {
            draw_mesh_command(next_mesh++);
        }
        if (c == chunk_count) {
            break;
        }
        const batch::Chunk& chunk = batch_.chunk(c);
        if (chunk.quad_count == 0) {
            continue;
        }
        // One chunk = one scissor: each chunk's clip (intersected with the
        // frame extent) applies before its draw. A clip that empties out
        // skips the chunk - its draws had nowhere to land.
        const VkRect2D scissor = chunk_scissor(chunk, fb_width, fb_height);
        if (scissor.extent.width == 0 || scissor.extent.height == 0) {
            continue;
        }
        // One chunk = one pipeline: the depth-tested 3D pipeline for a
        // perspective block's chunks, the 2D painter's one otherwise. Bound
        // on change only, after the skips - a skipped chunk never binds.
        const VkPipeline want = chunk.depth_test ? pipeline_3d_ : pipeline_;
        if (want != bound) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, want);
            bound = want;
        }
        vkCmdSetScissor(cmd, 0, 1, &scissor);
        if (geometry != Geometry::quads) {
            // First quad chunk, or the first after a mesh draw rebound the
            // vertex/index buffers to its own.
            vkCmdBindVertexBuffers(cmd, 0, 1, &arenas_[frame_slot].buffer,
                                   &offset);
            vkCmdBindIndexBuffer(cmd, index_arenas_[frame_slot].buffer, 0,
                                 VK_INDEX_TYPE_UINT16);
            geometry = Geometry::quads;
        }
        if (!tier_.bindless) {
            // Chunked tier: the chunk's own 32-slot table, rewritten only
            // after this slot's fence was waited and strictly before its
            // own bind.
            VkDescriptorSet set = chunk_sets_[frame_slot].sets[c];
            write_chunk_set(set, chunk);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                    pipeline_layout_, 0, 1, &set, 0, nullptr);
        } else if (!table_bound_for_quads) {
            // A mesh draw bound its sets under the mesh layout since the
            // table last bound for the batch layout.
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                    pipeline_layout_, 0, 1,
                                    &table_sets_[frame_slot], 0, nullptr);
            table_bound_for_quads = true;
        }
        mesh_layout_bound = false;  // the quad layout owns the bindings now
        vkCmdPushConstants(cmd, pipeline_layout_, VK_SHADER_STAGE_VERTEX_BIT,
                           0, static_cast<uint32_t>(sizeof(batch::Mat4)),
                           chunk.vp.m);
        // Chunk-local indices: firstIndex lands on this chunk's pattern
        // instance; vertexOffset rebases it onto the chunk's contiguous
        // vertices (4*(local q) + vertex_offset + k == the global quad).
        const uint32_t first_index = (chunk.vertex_offset / 4) * 6;
        vkCmdDrawIndexed(cmd, chunk.quad_count * 6, 1, first_index,
                         static_cast<int32_t>(chunk.vertex_offset), 0);
    }
}

Stats Renderer2D::stats() const {
    // frame_end's snapshot of the frame plus the registry state at call
    // time. An empty registry is the headless renderer - every field
    // reads zero by construction there.
    Stats out = last_stats_;
    out.textures =
        textures_.empty()
            ? 0u
            : static_cast<std::uint32_t>(textures_.size() -
                                         free_slots_.size());
    out.bindless = tier_.bindless;
    out.update_after_bind = tier_.update_after_bind;
    out.gpu_timing_supported = gpu_timestamp_pool_ != VK_NULL_HANDLE;
    out.gpu_frame_valid = gpu_frame_serial_ != 0;
    out.gpu_frame_ms = gpu_frame_ms_;
    out.gpu_frame_serial = gpu_frame_serial_;
    return out;
}

}  // namespace ws::ui::r2d
