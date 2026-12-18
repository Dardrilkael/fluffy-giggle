// apps/voxel_game - renderer.hpp: the game-space -> r3d draw bridge.
//
// One job: given the player's GAME-space pose and the world's chunk
// meshes, set the r3d scene (camera + light) and draw every mesh. The
// coordinate map lives here and in the mesher (world.cpp's frame note):
// game (x, y, z) -> render (x, -y, -z) - the 180-degree turn about the
// x axis, a proper rotation, so the camera's eye/target ride the same
// map the baked geometry did, with the camera's up (0, -1, 0): render
// +y is DOWN, so render-up is -y... spelled: the r2d::Camera3D
// defaults have up (0, -1, 0) which IS "game +y up" after the map.
//
// The camera's look direction: the player's look_direction() is GAME
// space; mapped it is (dx, -dy, -dz). The camera's eye looks at
// target = eye + mapped direction.

#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

#include <ws/math/vecmath.hpp>
#include <ws/ui/renderer2d.hpp>  // Camera3D
#include <ws/ui/renderer3d.hpp>  // draw_mesh, set_light

#include <ws/gameplay/tool_capabilities.hpp>

#include "async_mesher.hpp"
#include "chunk_occlusion.hpp"
#include "crack_atlas.hpp"
#include "frustum.hpp"
#include "localized_font.hpp"
#include "perf.hpp"
#include "player.hpp"
#include "texture_atlas.hpp"
#include "ui_theme.hpp"
#include "upload_budget.hpp"
#include "world.hpp"

namespace voxel {

// The scene's fixed light: mid-afternoon, a bit overhead and from the
// east - the terrain's top faces catch the full term, north/south
// faces stay dimmer (the classic voxel read).
[[nodiscard]] ws::ui::r3d::Light3D scene_light();

// One reusable twelve-edge wireframe cube. Create/destroy with the app;
// draw it after the world using the GAME-space voxel cell from the DDA.
[[nodiscard]] ws::core::Result<ws::ui::r3d::Mesh> create_target_outline();
[[nodiscard]] ws::core::Status destroy_target_outline(ws::ui::r3d::Mesh mesh);
void draw_target_outline(
    ws::ui::r3d::Mesh mesh, const World::RayHit& target,
    ColorPalette palette = ui_theme::active_palette);

// Sets the r3d scene for the frame: the camera from the player's pose
// (mirrored), the scene light. Call inside on_update, before the
// chunk draws.
// Builds the frame's scene (camera from the player's pose, the scene
// light), begins the r3d block, and hands the camera back - the game
// threads it into draw_world for the chunk culling.
[[nodiscard]] ws::ui::r2d::Camera3D begin_scene(const Player& player, float fov_degrees = 70.0f,
                                                   float render_distance = 260.0f,
                                                    bool cast_shadows = false);

// The per-tile block textures remain available for generic reference meshes
// and focused comparisons. Terrain draws use the one padded combined sheet.
[[nodiscard]] std::array<ws::ui::r2d::Texture, atlas::kTileCount>
load_tile_textures();
[[nodiscard]] ws::ui::r2d::Texture load_terrain_atlas();
[[nodiscard]] constexpr ws::ui::r3d::VoxelAtlasLayout
terrain_atlas_layout() noexcept {
  return {static_cast<std::uint8_t>(atlas::kAtlasColumns),
          static_cast<std::uint8_t>(atlas::kTilePixels),
          static_cast<std::uint8_t>(atlas::kAtlasGutter)};
}

// The crack overlay's assets (crack_atlas.hpp's destroy-stage PNGs):
// one texture per stage plus the slightly-oversized unit cube the
// overlay draws at the mining target.
[[nodiscard]] std::array<ws::ui::r2d::Texture,
                            crack_atlas::kStageCount>
load_crack_textures();
[[nodiscard]] ws::ui::r3d::Mesh create_crack_mesh();
// Draws the overlay when the mining clock is mid-dig: the cube at the
// target cell wearing the current destroy stage, hidden when idle.
void draw_crack_overlay(
    const ws::ui::r3d::Mesh& mesh,
    const std::array<ws::ui::r2d::Texture, crack_atlas::kStageCount>&
        textures,
    const ws::gameplay::MiningSession& mining,
    const World::RayHit& target,
    ColorPalette palette = ui_theme::active_palette,
    bool reduced_motion = false);

class VoxelRenderer {
 public:
  struct ChunkMesh {
    int cx = 0;
    int cy = 0;
    int cz = 0;
    RenderClass render_class = RenderClass::opaque;
    ws::ui::r3d::VoxelMesh mesh{};
    std::uint32_t index_count = 0;
    // std::map nodes are stable until their section unloads. This link is set
    // only when geometry and its snapshot-derived visibility commit together;
    // vector relocation therefore copies a valid link, never a mesh address.
    const occlusion::SectionVisibility* section_visibility = nullptr;
  };

  explicit VoxelRenderer(ws::jobs::JobSystem& jobs);
  ~VoxelRenderer();
  VoxelRenderer(const VoxelRenderer&) = delete;
  VoxelRenderer& operator=(const VoxelRenderer&) = delete;
  void rebuild_chunk(World& world, int cx, int cy, int cz,
                     perf::FrameTimings* timings = nullptr);
  void rebuild_chunk(World& world, int cx, int cz,
                     perf::FrameTimings* timings = nullptr) {
    rebuild_chunk(world, cx, 0, cz, timings);
  }
  bool request_rebuild_chunk(World& world, int cx, int cy, int cz);
  bool request_rebuild_chunk(World& world, int cx, int cz) {
    return request_rebuild_chunk(world, cx, 0, cz);
  }
  // Admits at most max_jobs dirty chunks, nearest to the priority origin
  // first. New generation and ordinary edits therefore share the same pool,
  // admission policy and lifecycle transitions.
  std::size_t request_dirty(World& world, std::size_t max_jobs = 4);
  // Updates the world-space X/Z origin used to prioritize queued mesh jobs.
  void set_priority_origin(float x, float z);
  // Admits completed meshes by packed upload bytes and a separate result cap.
  // Unadmitted results stay cached at their mesher address for a later update.
  void process_completed(World& world,
                         perf::FrameTimings* timings = nullptr);
  void set_upload_budget(MeshUploadBudget budget) { upload_budget_ = budget; }
  void set_occlusion_enabled(bool enabled) { occlusion_enabled_ = enabled; }
  [[nodiscard]] bool occlusion_enabled() const { return occlusion_enabled_; }
  [[nodiscard]] const MeshUploadBudget& upload_budget() const {
    return upload_budget_;
  }
  void rebuild_all(World& world,
                   perf::FrameTimings* timings = nullptr);
  // ChunkStreamer's pre-unload callback: cancel/forget the CPU job and retire
  // every GPU mesh at this address before the World drops its cells.
  void unload_chunk(int cx, int cz);
  void destroy_all();
  [[nodiscard]] AsyncChunkMesher::Stats mesh_stats() const {
    return async_mesher_.stats();
  }

  // The crack overlay's assets: loaded once (on_setup, when the GPU
  // context exists - never in the constructor) and drawn by the
  // playing frame through draw_crack_overlay.
  void load_crack_overlay() {
    crack_overlay_mesh_ = create_crack_mesh();
    crack_overlay_textures_ = load_crack_textures();
  }
  [[nodiscard]] const ws::ui::r3d::Mesh& crack_overlay() const noexcept {
    return crack_overlay_mesh_;
  }
  [[nodiscard]] const std::array<ws::ui::r2d::Texture,
                                 crack_atlas::kStageCount>&
  crack_textures() const noexcept {
    return crack_overlay_textures_;
  }

  [[nodiscard]] const std::vector<ChunkMesh>& chunk_meshes() const noexcept {
    return chunk_meshes_;
  }

  // --- draw_world's per-frame scratch -----------------------------------
  // The fixed world addressed a chunk by a slot index into a fixed array;
  // a sparse loaded set has no such index, so each mesh carries its own
  // chunk's answer instead. A section's class meshes stay in one contiguous
  // run (an upload replaces the run in place), so one AABB test still
  // covers them all and `run` identifies the chunk. Capacity is retained
  // between frames. The members are mutable because draw_world works on
  // a const renderer and these are the frame's answers, not state.
  struct FrameVisibility {
    bool in_frustum = false;
    bool occluded = false;
    std::size_t run = 0;
  };
  // Rebuilds the visibility scratch from this frame's frustum.
  void refresh_frustum(const culling::Frustum& frustum) const;
  enum class OcclusionStatus : std::uint32_t {
    complete = 0,
    exposed = 1,
    camera_blocked = 2,
    pending_neighbor = 3,
    disabled = 4,
  };
  struct OcclusionStats {
    OcclusionStatus status = OcclusionStatus::disabled;
    std::uint32_t visited = 0;
    std::uint32_t culled_sections = 0;
  };
  // Automatic mode skips exposed surface sections. A complete enclosed flood
  // culls unreachable sections; every other answer retains frustum visibility.
  void refresh_occlusion(const World* world,
                         const ws::ui::r2d::Camera3D& camera) const;
  [[nodiscard]] OcclusionStats occlusion_stats() const noexcept {
    return occlusion_stats_;
  }
  [[nodiscard]] const std::vector<FrameVisibility>& frame_visibility()
      const noexcept {
    return visibility_;
  }
  // One "already counted" bit per chunk run (the old fixed array's job),
  // cleared by refresh_frustum.
  [[nodiscard]] std::vector<bool>& counted_scratch() const noexcept {
    return counted_;
  }
  // Retained cutout/liquid pass buffer. One class at a time reuses its capacity.
  struct AlphaEntry { const ChunkMesh* mesh; std::size_t index; };
  [[nodiscard]] std::vector<AlphaEntry>& alpha_scratch() const noexcept {
    return alpha_scratch_;
  }

 private:
  bool upload_result(int cx, int cy, int cz,
                     const std::vector<CpuMeshData>& classes,
                     const occlusion::SectionVisibility& section_visibility,
                     perf::FrameTimings* timings = nullptr);

  std::vector<ChunkMesh> chunk_meshes_;
  // CPU worker output stays reusable across completed jobs.
  std::vector<CpuMeshData> cpu_mesh_scratch_;
  // Reused CPU upload staging; packed conversion output is copied here before creation.
  ws::ui::r3d::VoxelMeshData upload_scratch_;
  // Atomic replacement staging; capacity is retained between chunk uploads.
  std::vector<ChunkMesh> replacement_scratch_;
  AsyncChunkMesher async_mesher_;
  MeshUploadBudget upload_budget_{};
  float priority_x_ = 0.0f;
  float priority_z_ = 0.0f;
  std::vector<SectionCoord> dirty_scratch_;
  // Per-frame draw scratch (see the accessors above). Mutable: the frame's
  // culling answers are recomputed per frame, not renderer state.
  mutable std::vector<FrameVisibility> visibility_;
  mutable std::vector<bool> counted_;
  mutable std::vector<AlphaEntry> alpha_scratch_;
  mutable occlusion::SectionMap section_visibility_;
  mutable occlusion::FloodScratch occlusion_scratch_;
  mutable OcclusionStats occlusion_stats_{};
  bool occlusion_enabled_ = true;
  ws::ui::r3d::Mesh crack_overlay_mesh_{};
  std::array<ws::ui::r2d::Texture, crack_atlas::kStageCount>
      crack_overlay_textures_{};
};

// Far-to-near cutout/liquid order with deterministic section, mesh and source
// index tie-breakers. The helper is renderer-independent and directly testable.
void order_back_to_front(std::vector<VoxelRenderer::AlphaEntry>& entries,
                         const ws::ui::r2d::Camera3D& camera);

void draw_world(const VoxelRenderer& renderer,
                ws::ui::r2d::Texture terrain_atlas,
                const ws::ui::r2d::Camera3D& camera, float aspect,
                perf::Counters* counters = nullptr,
                bool cast_shadows = true, bool receive_shadows = true,
                const World* world = nullptr);

}  // namespace voxel
