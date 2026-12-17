# libs/gfx — CLAUDE.md

Guidance for Claude Code when working in this library. `libs/gfx` is the
**Vulkan device layer** promoted out of `ws::ui` (stage 3b): the loader,
the instance, the surface (via callback), physical-device/queue selection,
the device, the VMA allocator, — since phase B — the swapchain and
frame sync, and — since phase C — the device-memory/object helpers
(host-write/device-local buffers, images, shader modules) plus the
VMA-backed mesh buffer arena ui's renderer draws through. `ws::ui` is
the only consumer — apps never include this lib.

## The one rule: no Vulkan vocabulary under include/

The public headers (`ws/gfx/gpu.hpp`, `ws/gfx/swapchain.hpp`) carry zero
Vulkan types. Handles cross the lib boundary by ABI class, each getter
commented with the type it actually is (`// VkDevice`):

- **Dispatchable handles + VmaAllocator — `void*`.** VkInstance,
  VkPhysicalDevice, VkDevice, VkQueue, VkCommandBuffer and VmaAllocator
  are real pointers on every ABI (32- and 64-bit), so `void*` carries
  them everywhere.
- **Non-dispatchable handles — `std::uint64_t`.** VkSurfaceKHR,
  VkRenderPass, VkBuffer, VkImage, VkShaderModule and VmaAllocation are
  pointers on 64-bit ABIs but plain integers on 32-bit ones (armv7, x86),
  so no `void*` can carry them; they cross as a 64-bit integer. Neither
  cast direction is a plain static_cast on every ABI, so both sides go
  through helpers: the wrap side `gfx::handle_to_u64()`, the unwrap side
  `gfx::handle_from_u64<T>()` — reinterpret_cast where the handle is a
  pointer, static_cast where it is an integer. VmaAllocation rides the
  same integer but is VMA's own pointer typedef on every ABI; the
  consumer only hands it back to gfx.

The consumer (`ui`'s `src/app/app.cpp`, which includes volk.h) is the
single unwrap point. `volk`, `vma` and `vulkan-headers` are all PRIVATE
on the link line — if a Vulkan type or entry point ever needs to appear
in a signature, it goes through `void*`, `std::uint64_t` (handles) or a
plain `uint32_t` (formats), never the spelled type.

`gfx` also must not include platform or GLFW code: the surface arrives
through `SurfaceSource` — `{ instance_extensions (+ count),
create_surface(instance, &surface_out, user), user }` — wired in ui's
`app.cpp`, whose `ui_gfx_create_surface` adapts the `WindowHost` seam.
The extension POINTER array is copied into the lib at `init()`; the
caller's array may be a temporary, but the strings it points to must
outlive the `Gpu`.

## Staged lifecycle (the Android surface-loss contract)

- `init(source, options)` — the **context stage**: volk + instance
  (+ validation when `options.enable_validation`). Once per process.
- `attach_surface()` — the **window stage**: creates the surface via the
  stored callback; the FIRST attach also runs the **device stage**
  (selection, device, queue, allocator), which then survives every
  detach. A failure rolls back the surface it created.
- `detach_surface()` — surface only; device stage stays up.
- `shutdown()` — guarded, idempotent full teardown (surface →
  allocator/device → messenger/instance → `volkFinalize` LAST).

Order misuse (attach before init, double init) is a returned `Status`,
never a crash or an assert.

## Error handling

`core::Status` everywhere; gfx logs NOTHING on failure — the message
rides the `Status` and the consumer logs it (`core::log_error`). gfx
speaks only two info lines directly (the GPU it picked, the texture tier)
and two warns (validation layer missing on an opt-in, messenger create
failed). Codes are the anon-namespace constants in `gpu.cpp` (order 1,
loader/instance 100s, surface 200s, device 300s), `swapchain.cpp`
(the shared order code, then swapchain-creation 400s) and `memory.cpp`
(the shared order code, then the create calls' 500s); the category is
always `"gfx"`.

The one exception — `Swapchain`'s frame flow (acquire, the render-pass
pair, submit, present): a Vulkan failure there leaves no state to roll
back to (semaphores in flight, a command buffer half recorded), so it
logs `core::error` and `std::abort()`s — the policy the shell documented
when it owned this code. `Swapchain`'s creation/teardown calls
(create/recreate/destroy) still answer `Status` like everything else.

## The descriptor-indexing probe (M9, parameterized)

`DeviceOptions` carries the request: `want_bindless` +
`bindless_descriptor_limit` (ui passes the renderer batch's own
`kMaxBindlessTextures`, so the probe and the shader table can never
disagree). Every miss (1.0-only loader, no dialect, missing feature,
limits short of the requested table) degrades to the chunked fallback —
never a failure. The Vulkan-flavored queries stay in `gpu.cpp`; the
DECISION is the pure `decide_indexing()` in `src/gpu_choice.h`, tested
headless. The depth-format walk (`pick_depth_format`) is the same shape:
D32 → D24S8 → D16, chosen once at device selection, exposed as its
numeric value.

## The swapchain and frame sync (phase B)

`ws::gfx::Swapchain` owns everything tied to the presentation extent:
the swapchain, its image views, the depth attachment (one per swapchain
— VMA owns the image, the view is ours), the color+depth render pass,
the framebuffers, and the whole frame sync — `kMaxFramesInFlight`
frame slots (a fence, a command pool+buffer and an acquire semaphore
each) plus one render-finished semaphore per image. `ws::ui` holds one
Swapchain beside its Gpu and is the only consumer; the command buffer
crosses as `void*` and the render pass as `std::uint64_t`, per the
ABI-class rule above.

- **Lifecycle**: `create(Gpu&, fb_w, fb_h, options)` needs a Gpu with
  its device stage up and a surface attached (a dead Gpu is a `Status`,
  never a crash); a failed create cleans up after itself. `destroy()`
  is idempotent and keeps the Gpu + options, so create can run again on
  the re-attach path. `recreate(fb_w, fb_h)` is destroy+build with the
  full dead-Gpu guard. The Gpu must outlive the Swapchain.
- **Frame flow**: `acquire()` waits the slot fence BEFORE acquiring (the
  CPU throttle) and resets it only after the acquire succeeded — an
  out-of-date acquire bails having signaled nothing, the slot stays
  signaled and pristine. `VK_SUBOPTIMAL_KHR` is a success (the image IS
  acquired, its semaphore IS signaled): the frame must run and present,
  and `present()` folds the rebuild in once the frame has retired —
  never destroy a swapchain holding a live signaled semaphore.
  `submit()` waits the acquire semaphore at `COLOR_ATTACHMENT_OUTPUT`
  and signals the image's render-finished semaphore plus the slot
  fence; `present()` waits the image's semaphore.
  `begin_render_pass()` clears depth to 1.0 — the LEQUAL convention —
  through the color+depth pass, whose two explicit external subpass
  dependencies (color: `EXTERNAL`→`COLOR_ATTACHMENT_OUTPUT`, pairing
  with acquire's wait stage; depth: chained through the fragment-test
  stages) are what make the single shared depth image safe across
  frames in flight. `wait_frames()` waits every slot fence — the
  consumer's dev-only pipeline-rebake drain seam.
- **MSAA (Phase 4)**: `SwapchainOptions.want_msaa` (fed from
  `DeviceOptions.want_msaa`, an app opt-in) renders into a multisample
  color+depth pair and resolves to the swapchain image — the pass
  becomes `{color(ms), resolve, depth(ms)}` with the resolve subpass
  reference; the flag-off shape stays the classic two-attachment pass
  verbatim. The count is `choose_sample_count` (swapchain_choice.h)
  walking the limits' AND of framebufferColor/DepthSampleCounts
  best-first 8/4/2 with the 1-bit fallback — a device that supports
  none of them runs single-sample, never a failure. The answer crosses
  through `sample_count()` so the consumer's pipelines match it, and
  count drift rides the same pipeline-rebuild path format drift does.
  The MSAA color target is `TRANSIENT_ATTACHMENT` (tile memory, lazily
  allocated, never leaves the GPU). `Gpu::create_image` takes the
  sample count through `ImageDesc.samples` (1 = every image it made
  before Phase 4).
- **Choices**: the decision tables live in `src/swapchain_choice.h` as
  pure Vulkan-free helpers — surface format (the first preferred format
  offered in the required color space, else the surface's first entry),
  present mode (first preference supported, FIFO fallback; vsync-on
  never walks — FIFO is assigned directly, the one mode the spec
  guarantees), extent (the fixed current extent, else the framebuffer
  size clamped into the surface bounds; degenerate answers false),
  image count (min+1, clamped when the surface has a max), composite
  alpha (opaque, else the lowest supported bit). `swapchain.cpp` fills
  them from the surface queries and supplies the typed constants; the
  helpers only decide, so tests cover the tables headless.

## Device memory + object helpers (phase C)

`Gpu`'s memory/object methods (`src/memory.cpp`) are the ops ui's
renderer needs — sized to exactly its use, nothing speculative:

- **Buffers**: `BufferDesc.memory` selects `host_write` (sequential
  writes, persistently mapped — the old arena + upload-staging shape) or
  `device_local` (`VMA_MEMORY_USAGE_AUTO` plus an explicit device-local
  required flag, not host mapped). The field is defaulted and trailing,
  so existing `{size, usage}` callers retain host-write behavior.
  `flush_buffer` makes a host buffer's writes visible over an explicit
  `[offset, offset+size)` range, defaulting to the whole allocation
  (VMA may hand back non-coherent memory, so a writer flushes after
  filling `mapped`); `destroy_buffer` takes the create's handle pair.
- **Mesh buffer arena**: `ws/gfx/buffer_arena.hpp` is Vulkan-free public
  API over large device-local vertex/index blocks. Stable allocation IDs
  resolve to shared buffer/byte-offset handles; one payload can contain
  consecutive parts (vertices then indices). Defaults are 16 MiB blocks,
  1 MiB staging, four fenced staging slots and 256-byte alignment.
  Ordinary writes stage, flush and submit copies on the render queue;
  later same-queue draws are ordered after them without a per-write GPU
  wait. Acquisition polls fences and waits only if every slot is pending.
  Oversized writes grow retained staging after its old fence completes.
- **Retirement is the consumer's contract**: `release(id)` is called only
  after recorded frames-in-flight no longer reference the allocation.
  `compact()` relocates a sufficiently reclaimable block into a FRESH
  block, returns ID -> new allocation mappings and defers the old whole
  buffer to an explicit retired list. Never compact in place over ranges
  recorded frames may still read. `reclaim_retired_buffer(buffer)` is the
  matching frames-in-flight retirement point and accepts only buffers
  returned by `compact()`. Failed compaction leaves outputs empty and
  original allocations live. `shutdown()` requires an idle device.
- **Suballocation**: private `src/buffer_suballocator.h` is pure C++:
  deterministic first-fit, overflow-safe alignment, adjacent coalescing,
  internal-fragmentation accounting and checked compaction plans. A free
  tail is growth capacity in the only block but reclaimable storage when
  another block exists. Compaction inserts the required transfer/read
  memory dependencies; queue order alone is not treated as one.
- **Images**: `create_image` is the one shape ui uploads — device-local
  2D sample targets (one layer, optimal tiling, starting undefined); the
  mip count is the descriptor's — 1 flat, or the full
  floor(log2(max(w, h))) + 1 chain r2d blits down. The image VIEW stays
  the consumer's (a plain vk object, not memory).
- **Shader modules**: `create_shader_module` from SPIR-V words; the
  consumer casts the handle once and destroys after the pipelines are
  baked.
- **Guards**: each create clears its out record, validates the
  descriptor first (zero size/extent, empty words — detectable with no
  device), then requires the device stage; every failure is a `Status`.
  The destroys and the flush are null-tolerant no-ops, so failure-path
  teardown calls them uniformly — and a dead Gpu makes them no-ops too.
  Arena failures use category `gfx`, codes 504–507, and likewise return
  `Status` without logging.

Since this phase `ws::ui` links no VMA target and no `vk_mem_alloc.h`
include exists under `libs/ui`: r2d's arenas, staging buffers, textures,
mesh arena and shader modules all come through these methods, and the
public `allocator()` getter's only consumers are gfx's own TUs (this
file's creates, the swapchain's depth image).

## Layout

```
libs/gfx/
  include/ws/gfx/gpu.hpp        # Gpu, SurfaceSource, DeviceOptions, DescriptorIndexing — PUBLIC, ws/core only
  include/ws/gfx/swapchain.hpp  # Swapchain + Frame + SwapchainOptions, AcquireStatus/PresentStatus, kMaxFramesInFlight
  include/ws/gfx/buffer_arena.hpp # opaque mesh suballocation/staging/compaction, no Vulkan types
  src/gpu.cpp                   # the bootstrap: instance, selection, device, allocator, teardown
  src/gpu_choice.h              # pure, Vulkan-free decision helpers (the testable half)
  src/swapchain.cpp             # the presentation layer: swapchain, depth, render pass, framebuffers, frame sync
  src/swapchain_choice.h        # pure, Vulkan-free swapchain decisions (the testable half)
  src/memory.cpp                # device memory + object helpers: buffers, images, shader modules
  src/buffer_arena.cpp          # VMA-backed device-local blocks + fenced staging ring
  src/buffer_suballocator.h     # pure first-fit/coalescing/fragmentation/compaction planning
  src/vma_impl.cpp              # the workspace's single VMA_IMPLEMENTATION TU (moved from ui)
  tests/test_gfx.cpp            # headless: pure helpers/suballocator + null-state/lifecycle contracts
```

## What is NOT here

Pipeline helpers stay in ui: r2d builds its pipelines straight against
the VkDevice (plain vk calls — no vma involved), and wrapping them here
would be surface ui does not need. Do not add API surface speculatively —
keep it only as large as ui actually uses.

## Tests

```
ctest --preset debug -R gfx
```

Headless by contract: the pure helpers (device choice + the swapchain
choice tables + first-fit allocation/coalescing/fragmentation/compaction
plans and arithmetic overflow), the source-shape guards,
Gpu's/Swapchain's/BufferArena's null-state/lifecycle-misuse paths and the
phase-C memory/object guards (descriptor validation, the device-stage
Status, null-tolerant destroys) run without a GPU, and no test fakes a
Vulkan device — a machine-dependent probe is a bug, not coverage. Real
arena growth, staged offsets, compaction, retirement and idle behavior
are exercised by ui's opt-in `test_ui_mesh_gpu`, not by a fake gfx test.
