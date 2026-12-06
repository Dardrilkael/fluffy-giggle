# Plan: a general-purpose 3D rendering and asset system

Status: **proposal, planning only.** No code was changed, no branch was merged and no PR was opened to produce this document.

Review basis (so every claim can be re-checked):

| Item | Version |
|---|---|
| fluffy-giggle `main` | `b9484d4` (2026-12-04) |
| `feature/3d-asset-loader` | `300edce` (17 commits past merge-base `1f2ff67`) |
| Three.js | `0.187.0`, commit `a828667` (2026-12-04), `src/` and `examples/jsm/` read directly |

How the evidence was gathered, and its limits:

- **Read from source:** the whole `r3d` path (`libs/ui/include/ws/ui/renderer3d.hpp`, `src/render/renderer3d.cpp`, `renderer3d_math.h`, the mesh/shadow section of `renderer2d_device.cpp`, `shaders/mesh.vert|frag`, `shadow.vert`), `libs/gfx`, `libs/math`, the voxel renderer, the whole branch diff, and the Three.js renderer, scene graph, instancing, skinning, animation, material, shadow, post-processing and glTF loader files.
- **Built and measured (Linux, GCC 13.3, `libs/core;image;assets` only):** the branch importer and its tests, plus a throwaway probe over six Khronos sample models. The library was built **Debug**, so timings are upper bounds; memory figures are representative.
- **Not done:** no GPU or Vulkan run, no full-workspace build, no MSVC or Android build, `asset_viewer` was not built or run. Renderer behaviour below is therefore derived from source and from the repo's own documentation, not observed.

---

## 1. Findings in brief

1. **fluffy-giggle has a solid, careful Vulkan foundation but a narrow 3D renderer.** `r3d` is a static-mesh path with one directional light, up to 8 point lights, Blinn-Phong, one non-cascaded shadow map and one draw call per mesh. It is hosted *inside* `Renderer2D` in `libs/ui`, so it cannot yet serve an application that is not a `ws::ui` frame.
2. **Three.js is far broader** (scene graph, culling and sorting, instancing/batching, skinning/morphs, animation mixing, PBR plus ~8 physical extensions, cascaded/spot/point shadows, IBL, tone mapping, a post-processing library, a ~30-extension glTF loader). Most of that breadth is not worth copying 1:1; a dozen of its *ideas* are.
3. **`feature/3d-asset-loader` has a good design and does not build.** The importer, its tests and the CI wiring are well structured, and the merge into current `main` is textually clean. But at tip `300edce` the library fails to compile (an out-of-scope variable), the test file fails to compile, and the test file has no doctest `main` (§5.1). With four scratch fixes (not committed anywhere) all 7 test cases / 74 assertions pass, so the logic is sound.
4. **The branch's public data model should be settled before it merges.** The 96-byte fat `Vertex` (measured `sizeof` = 96, versus 32 bytes for `r3d::Vertex3D`), the duplicated math types and the decode-twice image path are cheap to change now and expensive after other code depends on them.
5. **Recommended architecture:** keep `ws::assets` renderer-free, add a headless `ws::scene`, and extract the 3D path from `Renderer2D` into a new `ws::render3d` built on `ws::gfx`, leaving `ws::ui::r3d` as a compatibility facade so `voxel_game` keeps working untouched. Build order and acceptance criteria are in §7.

---

## 2. Architecture comparison

| Area | Three.js r187 | fluffy-giggle `main` | Gap / note |
|---|---|---|---|
| **Scene graph** | `Object3D` tree, `matrixWorldNeedsUpdate` dirty flag, `layers` bitmask, `Group`/`LOD`/visibility (`src/core/Object3D.js`, 1741 lines) | None in the renderer. Callers pass a `Transform3D` per draw. `ws::assets::world_transforms` (branch) computes world matrices once. | Large. Needs a headless scene layer. |
| **Transform representation** | Position/quaternion/scale, composed matrix | `Transform3D`: translation + **uniform** scale + yaw/pitch/roll Euler; baked to quaternion for the shader | No non-uniform scale, no quaternion input, no matrix input. glTF nodes need all three. |
| **Mesh data** | `BufferGeometry` with arbitrary attributes, index, groups, morph attributes (`src/core/BufferGeometry.js`) | Fixed `Vertex3D` {pos, normal, uv} = 32 B; u32 indices; one `MeshData` per mesh | No tangents, vertex colours, 2nd UV, joints/weights. |
| **GPU mesh storage** | Per-attribute buffers; VAO caching (`WebGLBindingStates`) | **One host-visible `VkBuffer` per mesh** (vertices then u32 indices), staged-copy upgrade noted as "later" in `upload_mesh` | No device-local memory, no suballocation, a bind per draw. |
| **Asset loading** | `GLTFLoader.js` (5006 lines): ~30 extensions, Draco, meshopt, KTX2/Basis, WebP/AVIF | Branch only: `ws::assets` (cgltf private), 4 extensions, no Draco/meshopt/KTX2 | See §5. |
| **Materials** | `MeshStandardMaterial`/`MeshPhysicalMaterial` (clearcoat, sheen, transmission, iridescence, anisotropy, dispersion), Toon, Matcap, Lambert, Phong; program cache keyed by feature parameters (`WebGLPrograms.getProgramCacheKey`) | `MeshMaterial`: tint, optional base texture, Blinn-Phong strength/exponent, shadow flags, `depth_write`. Back-face culling is fixed in the pipeline. | No PBR, no normal/MR/occlusion/emissive maps, no per-material cull mode, no alpha-test, no per-texture sampler state. |
| **Colour management** | `ColorManagement`, output colour space, tone mapping (Linear, Reinhard, Cineon, ACES, AgX, Neutral) | Textures are `R8G8B8A8_UNORM`; swapchain preference list is UNORM; lighting runs in the stored (gamma) space | A linear workflow does not exist. Prerequisite for PBR. |
| **Lighting** | Ambient, hemisphere, directional, point, spot, rect-area, light probes | 1 directional + ambient, ≤ 8 frame-scoped point lights (`kMaxPointLights`), uniform block per frame slot | No spot, no area, no probes/IBL, hard cap of 8. |
| **Shadows** | Basic/PCF/VSM, directional/spot/point (cube atlas), custom depth/distance materials for alpha-tested casters; CSM in `examples/jsm/csm` | Directional only, one ortho map (2048² default, `WS_SHADOW_MAP_RESOLUTION` override) fitted to casters, 3×3 PCF, constants for bias in the shader, depth-only pass with **no fragment stage** | No cascades, no spot/point shadows, alpha-masked casters cast solid shadows. |
| **Culling / sorting** | Per-object frustum test, `painterSortStable` (group, renderOrder, material, variant, z) for opaque and `reversePainterSortStable` (back-to-front) for transparent (`WebGLRenderLists.js`); transmission pre-pass | Draws sorted by `(layer, camera epoch)` for weaving into 2D quads. `voxel_game` does its own per-chunk frustum culling with `ws::math::culling`. | No general culling or material/depth sort in the renderer. |
| **Instancing / batching** | `InstancedMesh` (per-instance matrix + colour + morph texture, bounding volumes), `BatchedMesh` (multi-draw, per-instance culling, sort, `optimize()`), `EXT_mesh_gpu_instancing` | `vkCmdDrawIndexed(..., instanceCount = 1, ...)` in all three call sites (`renderer2d_device.cpp` 1862, 2567, 2636). The full 128-byte push-constant budget is spent by `MeshPush`. | None. Push constants must stop carrying per-draw data first. |
| **Skinning / morphs** | `Skeleton.boneTexture` (data texture), `SkinnedMesh` bind modes; morph targets in a data-array texture | None (the branch importer retains joints/weights/skins/morph targets but nothing consumes them) | Absent. |
| **Animation** | `AnimationMixer`/`AnimationAction`/`PropertyMixer`: clip blending, crossfade, weights, loop modes, additive; string-path `PropertyBinding` | None (importer retains samplers/channels, does not evaluate) | Absent. |
| **Environment / IBL** | `PMREMGenerator`, `LightProbe`, background | None | Absent. |
| **Post-processing** | `EffectComposer` + ~30 passes (Bloom, SSAO, GTAO, SSR, FXAA, SMAA, TAA, Outline, LUT, DoF ...), plus the node-based `RenderPipeline` | None. MSAA is baked into the swapchain's render pass (`gfx::Swapchain`, `DeviceOptions.want_msaa`). | No offscreen HDR target, no pass chain. |
| **Render state** | `WebGLState` redundant-state elimination, `WebGLBindingStates` VAO cache | Pipelines created once; descriptor sets rebound after each switch between the batch and mesh layouts | Fine for now; becomes relevant with many materials. |
| **Occlusion / LOD** | `LOD` object, occlusion queries in the WebGPU backend | None | Optional, late. |
| **Picking** | `Raycaster` (272 lines) | `ws::physics` ray casts exist for physics bodies; no render-mesh picking | Needed by a viewer (select/inspect). |
| **Lifetime** | Explicit `dispose()` + events | Generation-counted handles, retire queue sized `kMaxFramesInFlight + 1` | fluffy-giggle is ahead (§4). |

---

## 3. What Three.js implements that fluffy-giggle lacks or does less completely

Ordered by how much a general-purpose 3D library would feel the absence:

1. **A scene representation** with cached world transforms, visibility layers and bounds. Without it every application re-invents hierarchy handling, and glTF scenes cannot be rendered correctly (the viewer currently bakes node transforms into vertex data, see §5.2).
2. **A real material model.** Metallic-roughness PBR with normal, occlusion, emissive and metallic-roughness maps, alpha modes (opaque / mask / blend), double-sided, unlit, texture transforms and per-texture samplers. fluffy-giggle has tint + one texture + Blinn-Phong.
3. **Instancing and batching** plus **frustum culling and render-list sorting**. These are the largest performance multipliers for scenes with repeated meshes and are what `voxel_game` re-implements privately.
4. **Skinning, morph targets and animation playback** (clip sampling, blending, crossfade). glTF characters cannot be shown without these.
5. **A linear colour pipeline with tone mapping.** Prerequisite for believable PBR and post-processing.
6. **Richer lights and shadows:** spot lights, more than 8 lights, cascaded shadows, spot/point shadows, alpha-tested shadow casters, image-based lighting.
7. **Post-processing:** at minimum bloom, tone-map/grade, an anti-aliasing option and selection outline.
8. **Broader asset support:** the common PBR extensions (`KHR_materials_emissive_strength`, `ior`, `specular`, `clearcoat`, `sheen`, `transmission`, `volume`, ...), `EXT_meshopt_compression`, Draco, KTX2/Basis, `EXT_mesh_gpu_instancing`.
9. **Transmission** (refractive materials) via an opaque-scene pre-pass (`WebGLRenderer.renderTransmissionPass`).
10. **Picking/raycasting against render geometry.**

---

## 4. What fluffy-giggle already does better

These are strengths to preserve through the redesign, each verified in source:

1. **Resource lifetime and memory management.** Generation-counted handles that fail loudly when stale (`mesh_alive`, warn-once per frame, nothing recorded); GPU buffers retired through a frames-in-flight queue so in-flight draws stay valid; per-frame-slot persistently-mapped vertex/index arenas and scene uniform blocks; VMA throughout. Three.js relies on callers invoking `dispose()`.
2. **No allocation in render loops**, written down as a workspace rule and reflected in the arena design.
3. **Vulkan engineering discipline.** Bindless probing with a documented chunked fallback tier; MSAA count chosen from device limits with a silent single-sample fallback; "optional equipment" policy (a failed mesh pipeline leaves 2D running); shadow-format fallback chain; debug-utils object names; per-frame-slot GPU timestamp queries in `voxel_game`; a GPU test that drives the real device half on a software ICD with the validation layer counted (`test_ui_mesh_gpu.cpp`, ~990 lines).
4. **Headless testability of CPU halves.** `renderer3d_math.h` (placement math, push layouts, shadow fit) and the generators are pure CPU and pinned by `test_ui_mesh.cpp` (~1050 lines), including a winding test against the actual camera matrix.
5. **Hard dependency boundaries.** No third-party header under `libs/*/include/`, enforced by `tools/check_deps.ps1`; `Result`/`Status` error handling with no exceptions across library boundaries; opaque handles across the `gfx` boundary.
6. **Platform reach.** The same renderer runs on Windows, Linux and Android (APK packaging in-tree). Three.js is a web renderer.
7. **Voxel-scale performance work.** Greedy meshing, bounded async meshing, per-chunk frustum culling and a documented benchmark protocol (`WS_VOXEL_BENCH*`) with p50/p95/p99 and GPU timings. This is the best existing regression gate for any renderer change.
8. **Defensive importer design on the branch.** Size limits enforced before resources are read, strict base64 validation, iterative (non-recursive) hierarchy walks, explicit "unsupported" errors instead of partial scenes. I found no byte-limit options in `GLTFLoader.js` (grep only; not an exhaustive audit), which fits a browser-sandboxed loader.

---

## 5. `feature/3d-asset-loader` review

### 5.1 Build state at tip `300edce` (GCC 13.3, configured with `WS_BUILD_LIBS="core;image;assets"`)

| # | Defect | Where | Effect |
|---|---|---|---|
| 1 | `unpack_error` is declared inside the per-primitive loop (line 624) but used later for skin inverse-bind matrices and animation samplers (lines 932, 1026, 1049) | `libs/assets/src/gltf.cpp` | **`ws_assets` does not compile.** Present since the first commit `8d33bc0`. An undeclared identifier is an error on every conforming compiler, so MSVC is expected to fail too (not verified). |
| 2 | `std::filesystem::u8path` is deprecated in C++20; the repo builds with `-Werror` | `gltf.cpp:444` | Fails on GCC. May only warn under MSVC. |
| 3 | A stray `)` after the second raw-string segment of `embedded_document()` | `libs/assets/tests/test_gltf.cpp:64` | Test file does not compile. |
| 4 | Missing `#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN` (every other suite has it) | `test_gltf.cpp` line 1 | `test_assets` cannot link (`undefined reference to main`). |

With four scratch fixes applied to a throwaway copy that was **not** committed or pushed (hoist the declaration to function scope, use `std::filesystem::path`, remove the stray `)`, add the doctest define): **7 test cases, 74 assertions, all pass.** The CI changes on the branch (`asset_viewer test_assets` in the Linux, ASan/UBSan and Windows jobs) will fail until these are fixed. The commits titled "ci(assets): build and test importer" suggest the branch was not built end-to-end after the final edits.

### 5.2 What exists

- **`libs/assets` (`ws::assets`)**, 1328-line `gltf.cpp`, 359-line public header, depends on `ws::core` + `ws::image`; cgltf v1.15 is PRIVATE. Lib rules are in `libs/assets/CLAUDE.md` (no GPU, no ui/gfx/physics, no network, Result-only).
- **Data model:** scenes and node hierarchy (`world_transforms` with cycle detection), meshes/primitives with expanded float vertices (position, normal, tangent, UV0, colour0, joints0, weights0, plus `additional_attributes` for other sets), morph targets, PBR material factors with per-slot `TextureInfo` (texcoord set, `KHR_texture_transform`), alpha mode, double-sided, unlit, samplers, images (encoded bytes retained, optionally decoded through `ws::image`), skins with inverse-bind matrices, cameras, `KHR_lights_punctual`, animation samplers/channels (imported, not evaluated).
- **Extensions:** `KHR_materials_unlit`, `KHR_texture_transform`, `KHR_mesh_quantization`, `KHR_lights_punctual`. Unknown *required* extensions fail explicitly. Draco, meshopt and sparse index accessors return explicit `unsupported_feature`. Extensions that are only *used* (not required) are silently ignored, which is spec-correct but means e.g. clearcoat/transmission/sheen content loads and renders without those effects (verified: `ClearCoatTest.glb` and `ToyCar.glb` both load, listing `KHR_materials_clearcoat`/`transmission`/`sheen` as used-not-required).
- **Limits:** document 128 MB, per-resource 256 MB, aggregate 512 MB, image 128 MB, enforced before reads for external files, data URIs and GLB chunks.
- **Tests:** 7 cases / 74 assertions (embedded glTF, GLB, external resources, malformed docs and hierarchy cycles, 50k-deep hierarchy, resource limits, base64 strictness). No test covers skins, animation, `KHR_texture_transform`, morph targets or any real-world file.
- **`apps/asset_viewer`** (484 lines, desktop-only, registered inside `if(NOT ANDROID)` in `apps/CMakeLists.txt`): loads a path from argv, auto-orbits. Per primitive it **bakes the node's world matrix into the vertices**, so a mesh shared by N nodes is uploaded N times; renders base-colour factor + base-colour texture only; sets `depth_write = false` for both mask and blend alpha modes (mask should be alpha-test); implements double-sided by duplicating back faces; reads only `TEXCOORD_0`; ignores skins, morphs, animation, normal/MR/occlusion/emissive maps and `KHR_texture_transform`; loads synchronously on the render thread.

### 5.3 Measured importer behaviour (probe over Khronos sample assets, Debug build)

| Model | Load | Primitives / verts | Images (decoded) | RSS delta | Notes |
|---|---|---|---|---|---|
| BoxAnimated | 0.2 ms | 2 meshes / 320 | 0 | +0.6 MB | animation imported |
| Fox | 19 ms | 1 / 1,728 | 3.0 MB | +4.0 MB | skin + 3 animations (63 channels) |
| CesiumMan | 40 ms | 1 / 3,273 | 3.0 MB | +4.5 MB | skin + 1 animation |
| ClearCoatTest | 29 ms | 27 / 20,106 | 5.1 MB | +8.4 MB | clearcoat ignored |
| ToyCar | 106 ms | 3 / 77,429 | 15.5 MB | +27 MB | clearcoat/transmission/sheen/texture_transform ignored |
| DamagedHelmet | 491 ms | 1 / 14,556 | **60.0 MB** | **+82 MB** for a 3.7 MB file | 5 textures decoded up front |

Takeaways: the importer handles real skinned and animated files; `sizeof(ws::assets::Vertex)` is **96 bytes** (per-vertex presence flags and every attribute always allocated); images are decoded eagerly in the importer **and again** in the viewer (`load_texture_from_memory` on `encoded_bytes`) while both encoded and decoded copies stay resident. Timings come from a Debug build and are upper bounds.

### 5.4 Conflicts

- **Textual:** none. `git merge-tree` of `origin/main` with the branch is clean; `main` has moved only by a `.gitignore` edit, removal of a stray `vc140.pdb`, and one planning doc.
- **Semantic / process:**
  - Root `CLAUDE.md` "Layout" does not list `libs/assets` (only `apps/CLAUDE.md` was touched).
  - `CMakePresets.json`: `assets` was added to the `linux` preset only. `android` and the others exclude it, which is fine for a desktop viewer but must be revisited before any game on Android loads glTF.
  - Parallel math vocabulary: `ws::assets::{Vec2,Vec3,Vec4,Mat4}` duplicate `ws::math` types, and `ws::assets::Mesh` shares a name with `ws::ui::r3d::Mesh` (different namespaces, but the viewer must fully qualify).
  - The viewer is coupled to the legacy `r3d` API and `r2d::load_texture_from_memory`; both change in §7 Phase 3, so the viewer should not grow features on the legacy path.
- **Other branches:** `feature/voxel-3d-glb-character` is fully merged into `main` (tip `7752456` is an ancestor) and contains no glTF code, so there is nothing to integrate from it.

### 5.5 Integration requirements (checklist, before merge)

1. Fix defects 1–4 and get the three CI jobs green.
2. Run `tools/check_deps.ps1`; add `assets` to the root `CLAUDE.md` layout; decide the Android preset question.
3. **Settle the public model** (§7 Phase 1): packed streams instead of a 96-byte AoS vertex, decide the math-type question, make image decoding lazy/optional by default.
4. Add generated-fixture tests for skins, animation, morph targets, `KHR_texture_transform`, and a Khronos sample matrix (§7 Phase 1 acceptance).
5. Keep the viewer building but freeze its rendering features until Phase 3 lands.

---

## 6. Which Three.js ideas to adopt, and which not to

**Adopt (adapted to Vulkan and this workspace):**

| Three.js idea | Source | fluffy-giggle form |
|---|---|---|
| Dirty-flag world-matrix propagation | `Object3D.updateMatrixWorld` | SoA transforms in parent-first order, version counters, one linear update pass (no recursion, no allocation) |
| Render list with opaque (pipeline/material/front-to-back) and transparent (back-to-front) sort keys | `WebGLRenderLists.js` | Extend the existing `(layer, epoch)` key; keep the 2D weave guarantees |
| Per-instance matrix/colour arrays + count | `InstancedMesh` | Instance data in a per-frame-slot storage buffer; `instanceCount > 1` draws |
| Mega-buffer + multi-draw + per-instance culling | `BatchedMesh` | Suballocated vertex/index pools and `vkCmdDrawIndexedIndirect` (Vulkan makes this native) |
| Joint matrices as GPU data | `Skeleton.boneTexture` | A storage/uniform buffer, not a texture (the texture is a WebGL workaround) |
| Programs cached by feature key | `getProgramCacheKey` | Pipeline-variant cache keyed by feature bits, via specialization constants to avoid shader-file explosion |
| Clip/action weight blending, crossfade, additive | `AnimationMixer`, `PropertyMixer` | Direct node/morph-index targets (no string property paths) |
| Tone-mapping operators; PMREM-style prefilter; CSM frustum splitting; transmission pre-pass | `ToneMappingFunctions`, `PMREMGenerator`, `CSM`, `renderTransmissionPass` | Shader functions and passes, implemented fresh |
| Custom depth material for alpha-tested casters | `customDepthMaterial` | Shadow-pass variant with an alpha-test fragment stage |
| `layers` bitmask, `LOD` | `Layers`, `LOD.js` | Bitmask on scene nodes; a distance-switch group |
| glTF extension priority list | `GLTFLoader.js` | Phase 1 and Phase 4 below |

**Do not copy:**

- The `Object3D` inheritance tree, event dispatch and mutable-everything style; use plain data plus handles.
- String-based `PropertyBinding` for animation targets.
- The node/TSL shader-graph system and the WebGL/WebGPU dual backend; this is a Vulkan-only codebase and GLSL with feature bits is sufficient.
- `EffectComposer`'s ping-pong of full render targets per pass; a small pass chain with aliased transient targets does the same job with less memory.
- The `dispose()` ownership pattern; the existing generation-handle + retire-queue model is stronger.

---

## 7. Target architecture

```
core ──► math ──► scene (headless)  ──► scene_assets (glue: Model → Scene)
  │        │             ▲
  │        └──► assets ──┘ (importer, CPU mesh processing; image, jobs)
  │
  └──► gfx ──► render3d ──► ui  (ui::r3d facade, Viewport3D widget)
                    ▲
          scene_render (glue: Scene → draw items)
```

Rules that keep it reusable:

- **`ws::assets`** stays renderer-free and scene-free (no GPU, no ui/gfx). It keeps its own plain POD types; conversion to `ws::math` happens in `ws::scene`. This keeps Eigen (the `ws::math` backing store) out of importer-only builds.
- **`ws::scene`** is headless CPU: transforms, hierarchy, bounds, culling, cameras, animation evaluation, picking. It does **not** depend on `ws::assets`; an optional `ws::scene_assets` glue target converts an `assets::Model` into a scene and a list of resource descriptions.
- **`ws::render3d`** depends on `ws::core`, `ws::math`, `ws::gfx`, `ws::jobs` and `ws::image`, **not** on scene or assets. It consumes plain descriptors (`MeshDesc`, `MaterialDesc`, `TextureDesc`, draw items), so a game with its own ECS can use it directly. An optional `ws::scene_render` glue target extracts draw items from a scene.
- **`ws::ui`** keeps the window, event loop and `AppShell`. `ws::ui::r3d` becomes a thin facade over `render3d` (so `voxel_game` and `ui_gallery` are untouched), and a new `Viewport3D` widget renders a `render3d` view to an offscreen target inside the dock/panel shell. An "independent" asset viewer is therefore an independent *app* over independent libs; windowing remains in `ws::ui` because no other lib owns it today.
- `render3d` runs in two modes: **embedded** (records into the caller's command buffer inside the caller's render pass, which is today's UI/voxel weave) and **offscreen** (owns its colour/depth/HDR targets, which post-processing and the viewer need).
- **Vulkan boundary:** `libs/gfx/CLAUDE.md` states `ws::ui` is the only consumer and the single unwrap point. `render3d` becomes a second one. Two options: (a) amend that rule, link `volk` PRIVATE in `render3d`, and extend `check_deps` accordingly; (b) grow `gfx` to wrap buffers, pipelines and render targets so `render3d` stays Vulkan-free. Recommendation: (a) now, with new helpers (device-local buffers, render targets, GPU timer) added to `gfx` as they become shared.
- **Coordinate convention:** new code uses glTF's right-handed Y-up. The legacy `r3d` facade keeps its current default (documented as Y-down under the default `Camera3D`) so existing consumers do not change.

---

## 8. Roadmap

Sizes are rough relative effort for one focused developer working with an agent: **S** a few days, **M** 1–2 weeks, **L** 3–5 weeks, **XL** more. They are estimates for ordering, not commitments.

### Dependency overview

```
P0 ──► P1 ──► P2 ──────────────┐
 │                             ├──► P6 (skinning) ──► P9 (viewer polish)
 └────► P3 ──► P4 (PBR) ──► P7 (lights/IBL) ──► P8 (post)
        │         ▲
        └──► P5 (instancing/culling) ◄── P2
```

P1 and P3 can run in parallel after P0. P4, P5 and P6 each need P3. P5 and P6 need P2.

---

### Phase 0: Stabilise the branch and record baselines (size **S**, blocks everything)

**Features / expected result.** `feature/3d-asset-loader` builds and passes on Linux, ASan/UBSan and Windows; current renderer behaviour is recorded so later phases have something to regress against.

**Existing files to modify.**
- `libs/assets/src/gltf.cpp` (hoist `unpack_error`; replace `u8path`), `libs/assets/tests/test_gltf.cpp` (stray `)`, doctest main).
- Root `CLAUDE.md` (layout line for `libs/assets`), `CMakePresets.json` (decide Android), `.github/workflows/ci.yml` (already wired).
- New `docs/PLAN_3D_BASELINE.md` recording: `test_ui_mesh` pass count; `voxel_game` fixed-camera scale benchmark p50/p95/p99 and GPU time at a stated seed/distance; importer load time and RSS for the six sample models in §5.3.

**New libraries / abstractions.** None.

**Dependencies.** None.

**Performance considerations.** The baselines are the deliverable: record draw calls, binds, vertex bytes and shadow-pass time using the existing `WS_VOXEL_BENCH_*` protocol and `stats()`.

**Tests / acceptance.**
- `cmake --build --preset linux --target asset_viewer test_assets` and `build/linux/bin/test_assets` pass; same under `linux-asan`; Windows job green.
- `check_deps` passes.
- The merge to `main` remains conflict-free (`git merge-tree`).
- Baseline document committed with exact commands so numbers are reproducible.

---

### Phase 1: Importer data model and CPU mesh processing (size **L**)

**Features / expected result.** A GPU-ready, compact, lazily-decoded importer model, and the CPU processing a renderer needs, so no renderer or app re-implements it. Do the model change **before** the branch merges.

**Features.**
1. **Packed per-primitive streams** replacing the 96-byte `Vertex`: separate arrays for positions, normals, tangents, UV sets, colours, joints, weights; presence implied by non-empty. Indices stored as `u16` or `u32` by vertex count. Keep a thin convenience accessor if needed.
2. **Lazy / optional image decode.** `decode_images = false` by default for renderer consumers; an `ImageRef` the consumer decodes (or hands straight to a GPU upload) on a worker job. Removes the double decode and the 60 MB eager decode on DamagedHelmet-class assets.
3. **Material coverage** needed by Phase 4: `KHR_materials_emissive_strength`, `KHR_materials_ior`, `KHR_materials_specular`, plus data-model fields (not shader work) for clearcoat/sheen/transmission/volume so the data is not lost.
4. **Generated data:** flat/smooth normals (angle-limited), **tangents** (MikkTSpace-compatible, private dependency or in-tree implementation), triangle-list conversion for strips/fans (currently done in the viewer's `make_triangles`), bounds.
5. **`EXT_meshopt_compression` decode** via `meshoptimizer` (small, permissive, PRIVATE). Optional post-process: vertex-cache/overdraw/fetch optimisation.
6. **Async load helper** over `ws::jobs` (importer API stays synchronous; orchestration is async): parse on a worker, decode images as separate jobs, marshal completion to the owner thread.
7. **Deferred:** Draco (large dependency), KTX2/Basis (Phase 10), sparse index accessors.

**Existing files to modify.** `libs/assets/include/ws/assets/gltf.hpp` and `src/gltf.cpp`; `libs/assets/tests/test_gltf.cpp`; `libs/assets/CLAUDE.md` and `README.md`; `cmake/ThirdParty.cmake` (meshoptimizer, optionally a MikkTSpace source); `apps/asset_viewer/src/main.cpp` (adapt to the new model only).

**New libraries / abstractions.** None new; optional private deps above. If ws::image needs it, add `Image::linear/srgb` hint and an HDR (`.hdr`) loader entry point (used by Phase 7).

**Dependencies.** P0.

**Performance considerations.**
- Vertex footprint target ≤ 40 bytes/vertex for a skinned PBR vertex *before* quantisation, ≤ 32 for static (today 96).
- Peak memory for DamagedHelmet-class files: no resident decoded copy unless requested; no double decode.
- Load on worker threads; no work on the render thread beyond handle creation.

**Tests / acceptance.**
- Existing 7 cases still pass after the model change.
- Generated fixtures (built in-test, like `embedded_document()`) cover: skin + inverse bind matrices, node/morph animation with linear/step/cubic samplers, morph targets, `KHR_texture_transform`, strips/fans, missing normals/tangents.
- Khronos sample matrix as a **non-committed** CI job (download and cache): BoxAnimated, Fox, CesiumMan, ClearCoatTest, DamagedHelmet, ToyCar, a meshopt-compressed sample. Each loads; counts match a checked-in expectations file; load RSS for DamagedHelmet-class under a stated budget.
- Tangent generation compared against reference output on a mirrored-UV asset (e.g. a normal/tangent mirror test model).
- A GLB parser fuzz target (mirroring `libs/net/tests/fuzz_frame_main.cpp`) runs in CI under ASan for a bounded time.

---

### Phase 2: `ws::scene` headless scene core (size **L**)

**Features / expected result.** A CPU scene library any application can use: hierarchy, transforms, bounds, culling, cameras, animation evaluation, picking. Correct glTF scene instantiation without baking transforms into vertices.

**Features.**
1. **Math completion in `ws::math`:** `Quat` slerp/from-axis-angle/to-matrix, TRS compose/decompose, `Mat4` inverse (affine fast path), look-at, perspective/ortho (incl. reversed-Z option). Today `vecmath.hpp` has `Quat` multiply/normalize/rotate only, and camera math lives in `libs/ui/src/render/batch_core` (`camera_vp3d`).
2. **Transform + node storage:** generational node handles, SoA local TRS, parent-first ordering, version counters, one-pass world update, layer bitmask, visibility.
3. **Bounds and culling:** AABB/sphere, plane extraction from a view-projection matrix (replace the eye/target-based `extract_frustum` in `libs/math/frustum.hpp`, which is still voxel-specific in its header comment), AABB/sphere/instance-list tests.
4. **Cameras:** perspective/orthographic from glTF `Camera`, orbit/fly controllers (viewer and games).
5. **Animation:** clip sampling (linear/step/cubic-spline, slerp for rotation), `Mixer` with layers, weights, crossfade and additive blending, node-target and morph-weight outputs, joint-matrix output array per skin. Direct targets, no string paths.
6. **Picking:** ray against bounds, then triangles (CPU), returning node + primitive + hit.
7. **`ws::scene_assets` glue:** `instantiate(const assets::Model&)` returns a scene and a resource manifest (meshes/materials/textures to create) that a renderer glue turns into GPU resources.

**Existing files to modify.** `libs/math/include/ws/math/vecmath.hpp` (+ new headers), `libs/math/include/ws/math/frustum.hpp`, `apps/voxel_game/src/` call sites of `culling::` (API kept), `cmake/WsHelpers.cmake` (`_ws_declare_lib(scene DEPENDS core math)`), `libs/CMakeLists.txt`, root `CLAUDE.md`, `CMakePresets.json`.

**New libraries / abstractions.** `libs/scene` (`ws::scene`), `libs/scene_assets` (`ws::scene_assets`).

**Dependencies.** P1 (data model) for the glue; the core library needs only `ws::math`.

**Performance considerations.**
- World update is a linear pass over contiguous arrays with no recursion or allocation; parallelise skeleton evaluation over `ws::jobs`.
- Culling is branch-light and batchable (SoA bounds); target tens of thousands of instances per frame on one core.
- Animation sampling uses a per-track cursor (consecutive-frame lookup), not a binary search each frame.

**Tests / acceptance.**
- World transforms equal `assets::world_transforms` on generated hierarchies, and equal a brute-force recompute after random edits (dirty-flag correctness).
- Quaternion/slerp properties (unit length, endpoints, shortest path); cubic-spline sampling equals the glTF spec's reference formula on spec-derived cases.
- Culling has **no false negatives** against brute-force on randomised scenes (false positives bounded).
- Animation: sampled Fox/CesiumMan poses at fixed times match precomputed expectations; crossfade weights sum to 1.
- Headless: the suite links no Vulkan or window code (same acceptance style as `test_ui_gui`).

---

### Phase 3: `ws::render3d` extraction and GPU foundations (size **XL**, highest risk)

**Features / expected result.** The 3D path becomes a standalone library with device-local geometry, per-draw data in buffers rather than push constants, offscreen targets and a reusable shader pipeline, with **zero visible change** for existing users.

**Features.**
1. **Extract** the mesh registry, mesh pipeline, shadow pass and recording out of `Renderer2D` into `ws::render3d::Renderer3D` (non-singleton, explicit lifecycle, both embedded and offscreen modes, §7). `ws::ui::r3d` keeps its public header and delegates.
2. **Device-local geometry** with staged uploads (`upload_mesh` already names this as the obvious upgrade), a **mega-buffer suballocator** for vertices and indices, and `firstIndex`/`vertexOffset` draws; destroy still retires through the frames-in-flight queue.
3. **Per-draw data in buffers.** `MeshPush` is exactly 128 bytes (the Vulkan guaranteed minimum push-constant size): vp (64) + rotation (16) + translation/scale (16) + tint/tex/surface/flags (16) + eye (16). Move per-view data (vp, eye) to the scene uniform block that already exists, per-draw data (model, material index, instance info) to a draw-data storage buffer, and push only a draw index. This unblocks instancing, skinning, non-uniform scale and material tables.
4. **Render targets in `gfx`:** colour/depth/HDR images with optional MSAA, framebuffers/render passes for offscreen, `Viewport3D` in `ws::ui` showing the target as a texture.
5. **Texture residency.** The bindless table is `kMaxBindlessTextures = 1024` slots shared with 2D; PBR materials use ~5 textures each (DamagedHelmet 5, ToyCar 8), so a Sponza-class scene exceeds it. Decide: raise the table to the device limit (descriptor indexing allows far more), add eviction/streaming, and keep a portable per-material descriptor-set path for devices without bindless.
6. **Shader toolchain.** `tools/compile_shaders.ps1` (PowerShell, pinned glslang 16.6.0, SPIR-V committed) cannot be run by Linux contributors. Port to a cross-platform script or a CMake step, keep the "committed words up to date" check in CI, and use specialization constants for variants so the file count does not multiply.
7. **Handle width.** 20-bit slot + 12-bit generation wraps after 4096 reuses of one slot (documented limit). With heavier create/destroy traffic consider 64-bit handles in the new API (facade keeps the 32-bit ids).
8. **Optional:** move the voxel benchmark's GPU timestamp queries into a shared `gfx::GpuTimer`.

**Existing files to modify.** `libs/ui/include/ws/ui/renderer3d.hpp` (becomes facade), `libs/ui/src/render/renderer3d.cpp`, `renderer3d_math.h`, `renderer2d.h`, `renderer2d.cpp`, `renderer2d_device.cpp` (mesh/shadow sections ≈ lines 1124–1900 plus the flush weave), `shaders/mesh.vert|frag`, `shadow.vert`, `mesh_spirv.h`, `libs/ui/src/app/app.cpp` (`record_shadow_pass` placement), `libs/gfx/include/ws/gfx/gpu.hpp`, `src/memory.cpp`, `swapchain.cpp`, `libs/gfx/CLAUDE.md`, `tools/compile_shaders.ps1`, `tools/check_deps.ps1`, root `CLAUDE.md`, `libs/ui/CLAUDE.md` (r3d section).

**New libraries / abstractions.** `libs/render3d` (`ws::render3d`: `Renderer3D`, `MeshId`, `MaterialId`, `TextureId`, `RenderTarget`, `DrawItem`, `FrameContext`); `ws::ui::Viewport3D`; in `gfx`: device-local buffer + transfer, render targets, GPU timer.

**Dependencies.** P0. Independent of P1/P2 (can run in parallel). P4, P5, P6, P7, P8 all need it.

**Performance considerations.**
- Draw-call and bind counts must not rise; expected to fall (mega-buffer binds once).
- The 3×3 PCF shadow lookup and 2048² map cost must be unchanged until Phase 7.
- No per-frame allocation; uploads use staging with fences/retire, never `vkDeviceWaitIdle`.
- Descriptor-set rebinding between the batch and mesh layouts is already known; measure it, do not assume.

**Tests / acceptance.**
- `test_ui_mesh` (all existing cases) and `test_ui_mesh_gpu` pass **unmodified** through the facade, in both texture tiers, with the validation layer count at zero.
- `voxel_game` fixed-camera benchmark is within noise of the P0 baseline (p95 frame time and GPU time) and the shadow-mode comparison (`full`/`no-receive`/`off`) keeps its deltas.
- Golden-image pixel readback for: lit cube, textured mesh, shadow receiver, point light, billboard-in-front-of/behind-mesh weave (existing GPU test infrastructure, lavapipe-capable).
- Offscreen mode renders a frame without a swapchain (headless GPU test).
- Device-loss/resize and Android surface-loss paths still follow the staged lifecycle in `libs/gfx/CLAUDE.md`.
- No `volk`/Vulkan type in any `libs/render3d/include/` header (`check_deps`).

---

### Phase 4: Colour pipeline and PBR materials (size **L**)

**Features / expected result.** glTF assets look correct: metallic-roughness PBR in a linear HDR pipeline with tone mapping. The viewer shows normal/MR/occlusion/emissive maps, alpha-test, and correct double-sided handling.

**Features.**
1. **Colour management:** `R8G8B8A8_SRGB` views for colour textures (base colour, emissive), `UNORM` for data textures; HDR intermediate target (`R16G16B16A16_SFLOAT`); tone-mapping pass with Khronos PBR Neutral, ACES and AgX; verify linear blit/mip support for the sRGB formats on the target devices. Opt-in per `render3d` view; the legacy facade stays in its current space so `voxel_game` visuals do not change.
2. **Material model:** base colour, metallic/roughness, normal (tangent attribute, with a derivative-based fallback when tangents are absent), occlusion, emissive (+ `emissive_strength`), vertex colours, second UV set, `KHR_texture_transform`, per-texture sampler state (wrap/filter/anisotropy). Cook-Torrance GGX with height-correlated Smith visibility and Schlick Fresnel.
3. **Alpha modes:** opaque; mask (fragment discard with cutoff); blend (sorted, no depth write). Per-material **cull mode** (replaces the viewer's geometry duplication for double-sided). Unlit.
4. **Pipeline variant cache** keyed by feature bits via specialization constants; legacy Blinn-Phong remains one variant.
5. **Conversion helper** from `assets::Material` to `MaterialDesc` lives in `ws::scene_render`/viewer glue, not in `ws::assets`.
6. **Extension-driven extras, in priority order:** `ior`, `specular`, then clearcoat and sheen; transmission/volume/anisotropy/iridescence stay in Phase 10.

**Existing files to modify.** `libs/render3d/*` (from P3), `shaders/` (new `pbr.frag`, `tonemap.frag`), `tools/compile_shaders.ps1` replacement, `libs/image/include/ws/image/image.hpp` (sRGB/HDR hints if not done in P1), `apps/asset_viewer/src/main.cpp` (port to render3d + materials).

**New libraries / abstractions.** `MaterialDesc`, material table buffer, `TonemapSettings`; no new lib.

**Dependencies.** P3 (render targets, per-draw buffers); P1 (tangents, emissive strength).

**Performance considerations.**
- Material parameters live in a table buffer indexed by material id; no per-draw descriptor-set changes in the bindless tier.
- Sort by pipeline variant then material to minimise state changes; shader permutations bounded via specialization constants.
- HDR target doubles colour bandwidth; measure on the Android target before enabling by default there.

**Tests / acceptance.**
- White-furnace test (rough dielectric/metal spheres in a uniform white environment return ≈ 1 within tolerance, i.e. energy conservation).
- Golden images for: base colour, metallic/rough sweep spheres, normal-map and mirrored-tangent models, emissive, alpha mask vs blend, double-sided plane.
- sRGB round-trip: a known texel renders to the expected output value.
- Legacy path pixel-identical to the P0 golden images with the new pipeline disabled.
- Validation layer count zero; shader-variant count and compile warnings reported in CI.

---

### Phase 5: Instancing, batching, culling and sorting (size **M**)

**Features / expected result.** Repeated meshes render in one draw; off-screen objects are skipped; opaque and transparent ordering is automatic.

**Features.**
1. `draw_mesh_instanced` and persistent instance buffers: per-instance transform + colour + material override in a per-frame-slot storage buffer; `instanceCount > 1` draws (all existing sites pass 1).
2. **CPU culling** at node and instance level using `ws::scene` bounds; compacted instance lists.
3. **Render queue:** opaque sorted by pipeline → material → front-to-back; transparent back-to-front (Three's `painterSortStable` and `reversePainterSortStable` ideas), still honouring `(layer, camera epoch)` for the 2D weave.
4. **Shared-mesh fix:** the viewer and `scene_render` upload a mesh once and instance it per node (today a shared mesh is baked per node).
5. **Optional:** `vkCmdDrawIndexedIndirect` with a compute culling pass, behind a feature probe (GPU-driven path for very large counts); `LodGroup` in `ws::scene`.
6. `voxel_game` may adopt the mega-buffer/instancing benefits but its greedy-meshed chunks remain separate meshes.

**Existing files to modify.** `libs/render3d/*`, `libs/ui/src/render/renderer2d.cpp` (frame_end weave), `apps/voxel_game/src/renderer.cpp` (optional adoption of shared culling), `libs/math/include/ws/math/frustum.hpp` (consolidation).

**New libraries / abstractions.** `InstanceBuffer` handle, `RenderQueue` with sort keys.

**Dependencies.** P3; P2 for scene-level culling.

**Performance considerations.**
- Target: N identical meshes cost one draw call and one instance upload per frame, regardless of N.
- CPU culling cost is measured per 10k/100k instances; the GPU-driven path is justified only if CPU culling dominates.
- Instance storage is per-frame-slot persistently mapped (no allocation, same pattern as existing arenas).

**Tests / acceptance.**
- A 10,000-instance test scene issues 1 draw call (read from `stats()`), and pixel-matches the same scene drawn as 10,000 individual draws.
- Culling never removes a visible instance (randomised vs brute-force) and removes ≥ the expected fraction for a known off-screen set.
- Sort order unit tests: opaque stable by key, transparent strictly back-to-front, layer/epoch weave unchanged (existing frame_end tests still pass).
- `voxel_game` benchmark does not regress versus P0.

---

### Phase 6: Skinning, morph targets and animation playback on the GPU (size **L**)

**Features / expected result.** Glb characters animate: skeletal skinning, morph targets, mixer-driven playback with crossfade, shown in the viewer.

**Features.**
1. Skinned vertex layout (joints u8/u16×4, weights unorm) and a **joint-matrix storage buffer** per skeleton per frame slot (a buffer, not Three's bone texture).
2. Vertex-shader skinning variant; normals/tangents skinned; skinned shadow-caster variant.
3. Morph targets: sparse/dense delta buffers with per-instance weights; blended in the vertex stage.
4. `ws::scene` mixer output feeds the joint arrays each frame; worker-thread evaluation via `ws::jobs`, results published at frame boundary.
5. Viewer: animation list, play/pause/scrub, speed, crossfade between clips.

**Existing files to modify.** `libs/render3d/*`, `shaders/` (skin/morph variants), `libs/scene/*`, `apps/asset_viewer/src/main.cpp`.

**New libraries / abstractions.** `SkeletonBuffer`, `MorphTargetSet`.

**Dependencies.** P2 (animation evaluation), P3 (per-draw data), P4 (materials) recommended; P5 for instanced skinned crowds (optional).

**Performance considerations.**
- Skinning on the GPU; per-frame upload is `joints × 64 bytes`, written once into a persistently mapped slot.
- Animation evaluation parallel across skeletons, no allocation per frame.
- Shadow pass must skin too (otherwise shadows pop to bind pose).

**Tests / acceptance.**
- CPU reference skinning of Fox/CesiumMan at fixed times matches GPU readback within tolerance.
- Morph weight sweep golden images; zero-weight equals base mesh.
- Crossfade at t = 0.5 equals the average of the two poses.
- Skinned shadow golden image shows the animated silhouette.

---

### Phase 7: Lighting, shadows and image-based lighting (size **L**)

**Features / expected result.** Lighting scales beyond one sun and eight points, shadows hold up over large scenes, and PBR materials get ambient reflection.

**Features.**
1. **Light buffer** (storage buffer) with directional, point and **spot** lights (spot is already imported from `KHR_lights_punctual`); clustered or tiled culling for large counts; remove the hard cap of 8.
2. **Cascaded shadow maps** (frustum split + texel-stable fitting) for the directional light; spot-light shadow maps; point-light shadows via cube faces/atlas; a shadow atlas with budget.
3. **Configurable filtering/bias** (uniforms instead of constants in `mesh.frag`), optional PCSS later.
4. **Alpha-tested shadow casters** (fragment stage in the shadow pass), skinned and instanced casters.
5. **IBL:** equirect/cubemap loading (HDR via `ws::image`), irradiance (SH or map), prefiltered specular mip chain, BRDF LUT; sky/background pass.
6. Baked occlusion maps are used from P4; screen-space AO is Phase 8.

**Existing files to modify.** `libs/render3d/*`, `shaders/` (`shadow.vert` + new shadow fragment, `mesh.frag` → `pbr.frag` lighting include), `libs/image/*` (HDR loader if not done).

**New libraries / abstractions.** `LightSet`, `ShadowAtlas`, `Environment` (IBL asset).

**Dependencies.** P3, P4.

**Performance considerations.**
- Per-cascade culling using scene bounds; one depth-only pass per cascade/face with instancing.
- Shadow resolution and cascade count are settings with documented GPU cost measured via timestamp queries (extend the voxel `full`/`no-receive`/`off` method).
- IBL prefilter runs at load/on environment change, not per frame.

**Tests / acceptance.**
- Golden images: spot cone falloff, N = 64 lights vs a CPU reference sum, cascade seams absent on a long plane, alpha-masked tree shadow, point-light cube shadow.
- Shimmer test: moving the camera by sub-texel amounts leaves shadow edges stable (texel snapping).
- White-furnace test with IBL returns ≈ 1.
- Budget test: shadow-atlas allocation fails cleanly (Result) when over budget, never overflows.

---

### Phase 8: Post-processing chain (size **M**)

**Features / expected result.** A small, data-driven pass chain on an offscreen HDR target.

**Features.**
1. **Pass chain** with transient targets aliased where lifetimes do not overlap: scene (MSAA resolve to HDR) → optional SSAO/GTAO → bloom (threshold + dual-filter or Karis downsample chain) → tonemap + colour grade (optional LUT) → FXAA (or SMAA) → UI composite.
2. **Selection outline** (ID or stencil based), needed by the viewer.
3. Per-pass enable and parameters as plain settings structs (`ws::settings`-friendly), not a node graph.
4. GPU timing per pass through the shared `gfx::GpuTimer`.

**Existing files to modify.** `libs/render3d/*`, `libs/gfx/*` (targets, MSAA resolve to offscreen), `libs/ui/src/app/app.cpp` (composite order), `shaders/`.

**New libraries / abstractions.** `PostChain`, `PassTarget` pool.

**Dependencies.** P3 (render targets), P4 (HDR/tone mapping).

**Performance considerations.**
- Bloom at reduced resolution; combine adjacent full-screen passes where possible; report cost per pass.
- Transient target aliasing keeps memory flat as passes are added.
- MSAA interplay: today the resolve lives in the swapchain's render pass; the offscreen path resolves into the HDR target and the swapchain pass becomes a plain composite.

**Tests / acceptance.**
- Each pass toggles independently and the disabled chain is bit-identical to the P4 output.
- Golden images per effect at fixed settings; bloom conserves energy on a known bright point within tolerance.
- Memory test: adding passes does not grow transient memory beyond the aliased peak.
- Resize recreates targets without validation errors.

---

### Phase 9: Asset viewer as the integration vehicle (size **M**, incremental from P1 onward)

**Features / expected result.** `apps/asset_viewer` becomes a `ws::ui::AppShell` application exercising every phase, and the template for other apps.

**Features.** Dockable `Viewport3D`, scene-tree panel, material/texture inspector, animation panel, light and environment controls, post-processing toggles, camera orbit/fly/frame-selection, click-to-select picking, stats overlay (draw calls, triangles, GPU ms per pass), drag-and-drop open, recent files (via `ws::platform`), background loading with progress (`ws::jobs`, `job_progress`), keyboard shortcuts through `ws::app` commands.

**Existing files to modify.** `apps/asset_viewer/*` (grow in step with P1–P8), `apps/CLAUDE.md`, `libs/ui/src/shell/*` only if the shell needs a hook.

**New libraries / abstractions.** None.

**Dependencies.** Grows with each phase; picking needs P2.

**Performance considerations.** The viewer is the reference for the budgets above: it reports per-frame CPU/GPU time and never loads on the render thread.

**Tests / acceptance.**
- Scripted scenario via the existing fake dialogs/platform seams: open each Khronos sample, assert load success, node/mesh counts and a screenshot hash within tolerance.
- No frame hitch above a stated budget while loading ToyCar-class assets in the background.
- The app links only `ws::` targets (`check_deps`).

---

### Phase 10: Optional and advanced (as needed, each size **M** or more)

- **KTX2 / Basis Universal** textures (GPU-compressed, mip-complete), with a BCn/ASTC transcode target per device.
- **Draco** mesh compression (large dependency; only if assets require it).
- **Transmission, volume, anisotropy, iridescence, dispersion** (transmission needs the opaque-scene pre-pass).
- **GPU-driven culling and indirect draws**, order-independent transparency, SSR, TAA, depth of field.
- **Occlusion culling**, mesh simplification / automatic LOD generation (via meshoptimizer).
- **`EXT_mesh_gpu_instancing`** and `KHR_materials_variants`.

---

## 9. Cross-cutting risks and open decisions

| # | Item | Why it matters | Suggested resolution |
|---|---|---|---|
| 1 | Minimum device tier (bindless? device-local memory? descriptor indexing limits?) on Android | Decides the texture-table design and whether HDR is on by default there | Decide during Phase 3 (texture residency); keep the per-material descriptor-set path regardless |
| 2 | Second Vulkan "unwrap" consumer | Contradicts `libs/gfx/CLAUDE.md` today | Amend the rule and `check_deps` (option a in §7) |
| 3 | Shader toolchain is PowerShell-only | Linux cannot regenerate SPIR-V; each new variant multiplies work | Cross-platform script/CMake step + CI up-to-date check in P3 |
| 4 | Behavioural drift for existing apps | `voxel_game` and `ui_gallery` depend on current visuals and perf | Facade stays; P0 baselines; golden images; benchmark gate on every phase |
| 5 | 12-bit handle generation, 1024-slot texture table | Both documented limits become real with asset-scale content | 64-bit handles in the new API; larger/streamed table |
| 6 | Dependency growth (meshoptimizer, MikkTSpace, later Basis/Draco) | Workspace rule: PRIVATE, wrapped, no third-party headers in public includes | Add each behind a ws wrapper; list in `cmake/ThirdParty.cmake` |
| 7 | Scope creep toward a full engine | The goal is a reusable library, not a Three.js port | Hold to the §6 "do not copy" list; each phase must ship a working viewer milestone |
| 8 | Coordinate/winding conventions | Legacy defaults differ from glTF; mirrored transforms flip winding | New code is glTF-native; golden tests for mirrored nodes; facade preserves legacy |

## 10. Recommended next steps

1. Fix the four build defects on `feature/3d-asset-loader` (Phase 0), confirm green CI, and record the baselines.
2. Before merging that branch, finalise the importer's public model (Phase 1 items 1–2 are the breaking ones).
3. In parallel, start Phase 3 design work (an ADR covering the Vulkan-boundary rule, per-draw buffers, offscreen targets and the facade), since it is the longest pole and everything visual depends on it.
4. Then proceed P2, P4, P5, P6, P7, P8 in the order of the dependency diagram, keeping the viewer working at the end of each phase.
