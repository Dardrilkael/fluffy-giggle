// apps/voxel_game - renderer.cpp: the scene bridge (see renderer.hpp).

#include "renderer.hpp"

#include "accessibility.hpp"
#include "frustum.hpp"
#include "localized_font.hpp"
#include "texture_atlas.hpp"
#include "voxel_packing.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <chrono>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <utility>

#include <ws/core/log.hpp>

namespace voxel {

std::array<ws::ui::r2d::Texture, atlas::kTileCount>
load_tile_textures() {
  // One GPU texture per tile: the generated header's per-tile PNG bytes
  // through the engine's own memory decoder (no filesystem seam - the
  // same bytes on every host, Android included). The white fallback on
  // a dead decode is the load's own contract; the app checks the id
  // and warns (that tile shades its flat tint alone).
  std::array<ws::ui::r2d::Texture, atlas::kTileCount> out{};
  for (int i = 0; i < atlas::kTileCount; ++i) {
    std::size_t bytes = 0;
    const std::uint8_t* png = atlas::tile_png(i, bytes);
    out[i] = ws::ui::r2d::load_texture_from_memory(png, bytes);
  }
  return out;
}

std::array<ws::ui::r2d::Texture, crack_atlas::kStageCount>
load_crack_textures() {
  // Same pattern as the tile atlas: the embedded destroy-stage PNGs
  // through the engine's memory decoder, no filesystem seam.
  std::array<ws::ui::r2d::Texture, crack_atlas::kStageCount> out{};
  for (int i = 0; i < crack_atlas::kStageCount; ++i) {
    std::size_t bytes = 0;
    const std::uint8_t* png = crack_atlas::stage_png(i, bytes);
    out[static_cast<std::size_t>(i)] =
        ws::ui::r2d::load_texture_from_memory(png, bytes);
  }
  return out;
}

ws::ui::r3d::Mesh create_crack_mesh() {
  // The crack overlay mesh: a unit cube, scaled slightly larger at draw
  // time so the stage texture never z-fights the block it covers.
  const auto cube = ws::ui::r3d::generate_cube(1.0f);
  const auto crack = ws::ui::r3d::create_mesh(cube);
  return crack.has_value() ? *crack : ws::ui::r3d::Mesh{};
}

void draw_crack_overlay(
    const ws::ui::r3d::Mesh& mesh,
    const std::array<ws::ui::r2d::Texture, crack_atlas::kStageCount>&
        textures,
    const ws::gameplay::MiningSession& mining,
    const World::RayHit& target, ColorPalette palette,
    bool reduced_motion) {
  // Crack overlay: textured cube at the mining target, advancing
  // through the destroy stages as the session progresses. Hidden when
  // idle, when the mesh never materialized, or when a stage texture
  // fell back to white.
  const int crack = accessibility::presented_crack_stage(
      mining.crack_stage(10), reduced_motion);
  if (crack < 0 || !target.hit || mesh.id == 0 ||
      textures[static_cast<std::size_t>(crack)].id == 0) {
    return;
  }
  ws::ui::r3d::Transform3D xform{};
  xform.translation[0] = static_cast<float>(target.cell.x) + 0.5f;
  xform.translation[1] = -static_cast<float>(target.cell.y) - 0.5f;
  xform.translation[2] = -static_cast<float>(target.cell.z) - 0.5f;
  xform.scale = 1.004f;
  ws::ui::r3d::MeshMaterial material;
  material.tint = ui_theme::palette_for(palette).crack_overlay;
  material.texture = textures[static_cast<std::size_t>(crack)];
  material.casts_shadow = false;
  material.receives_shadow = false;
  material.depth_write = false;
  ws::ui::r3d::draw_mesh(mesh, xform, material);
}



namespace {

void append_outline_bar(ws::ui::r3d::MeshData& out,
                        const ws::ui::r3d::MeshData& unit_cube,
                        float cx, float cy, float cz,
                        float sx, float sy, float sz) {
  const auto base = static_cast<std::uint32_t>(out.vertices.size());
  for (const auto& source : unit_cube.vertices) {
    auto vertex = source;
    vertex.pos[0] = source.pos[0] * sx + cx;
    vertex.pos[1] = source.pos[1] * sy + cy;
    vertex.pos[2] = source.pos[2] * sz + cz;
    out.vertices.push_back(vertex);
  }
  for (const std::uint32_t index : unit_cube.indices) {
    out.indices.push_back(base + index);
  }
}

}  // namespace

ws::core::Result<ws::ui::r3d::Mesh> create_target_outline() {
  // Twelve slim cuboids form a crisp wireframe just outside the voxel.
  // Build once and move the mesh per frame; no per-frame GPU allocations.
  constexpr float edge = 1.025f;
  constexpr float thickness = 0.018f;
  const auto cube = ws::ui::r3d::generate_cube(1.0f);
  ws::ui::r3d::MeshData outline;
  outline.vertices.reserve(cube.vertices.size() * 12);
  outline.indices.reserve(cube.indices.size() * 12);
  for (int sy : {-1, 1}) {
    for (int sz : {-1, 1}) {
      append_outline_bar(outline, cube, 0.0f,
                         static_cast<float>(sy) * 0.5f * edge,
                         static_cast<float>(sz) * 0.5f * edge,
                         edge, thickness, thickness);
    }
  }
  for (int sx : {-1, 1}) {
    for (int sz : {-1, 1}) {
      append_outline_bar(outline, cube,
                         static_cast<float>(sx) * 0.5f * edge, 0.0f,
                         static_cast<float>(sz) * 0.5f * edge,
                         thickness, edge, thickness);
    }
  }
  for (int sx : {-1, 1}) {
    for (int sy : {-1, 1}) {
      append_outline_bar(outline, cube,
                         static_cast<float>(sx) * 0.5f * edge,
                         static_cast<float>(sy) * 0.5f * edge, 0.0f,
                         thickness, thickness, edge);
    }
  }
  return ws::ui::r3d::create_mesh(outline);
}

ws::core::Status destroy_target_outline(ws::ui::r3d::Mesh mesh) {
  return ws::ui::r3d::destroy_mesh(mesh);
}

void draw_target_outline(ws::ui::r3d::Mesh mesh,
                         const World::RayHit& target, ColorPalette palette) {
  if (!target.hit || mesh.id == 0) return;
  ws::ui::r3d::Transform3D transform{};
  transform.translation[0] = static_cast<float>(target.cell.x) + 0.5f;
  transform.translation[1] = -static_cast<float>(target.cell.y) - 0.5f;
  transform.translation[2] = -static_cast<float>(target.cell.z) - 0.5f;
  ws::ui::r3d::MeshMaterial material;
  material.tint = ui_theme::palette_for(palette).target_outline;
  material.casts_shadow = false;
  material.receives_shadow = false;
  ws::ui::r3d::draw_mesh(mesh, transform, material);
}

ws::ui::r3d::Light3D scene_light() {
  // The direction TO the light (r3d::set_light normalizes): from the
  // east and overhead in GAME space, mapped to render space by the
  // same proper rotation the mesher uses (x, -y, -z - the 180-degree
  // turn about the x axis).
  ws::ui::r3d::Light3D light;
  light.dir[0] = 0.55f;   // east
  light.dir[1] = -0.82f;  // GAME up -> render -y (the rotation)
  light.dir[2] = -0.18f;  // GAME slightly-north -> render -z
  light.color[0] = light.color[1] = light.color[2] = 1.0f;
  light.ambient = 0.35f;  // the shadow-side floor: dark, not black
  return light;
}

ws::ui::r2d::Camera3D begin_scene(const Player& player, float fov_degrees,
                                          float render_distance, bool cast_shadows) {
  // The player's GAME-space eye and look, mapped to render space by
  // world.hpp's game_to_render - the SAME map the mesher baked the
  // geometry with, so the camera and the world can never disagree
  // about the frame (the first build's mirror-vs-rotation drift is
  // exactly the bug this centralization closes).
  const ws::math::Vec3 eye = player.eye_position();
  const ws::math::Vec3 look = player.look_direction();

  ws::ui::r2d::Camera3D camera;
  camera.eye[0] = game_to_render(eye.x, 0);
  camera.eye[1] = game_to_render(eye.y, 1);
  camera.eye[2] = game_to_render(eye.z, 2);
  camera.target[0] = game_to_render(eye.x + look.x, 0);
  camera.target[1] = game_to_render(eye.y + look.y, 1);
  camera.target[2] = game_to_render(eye.z + look.z, 2);
  // up (0, -1, 0) is the default already: render +y is DOWN, so
  // "up" on screen is -y in render space = +y in game space.
  camera.up[0] = 0.0f;
  camera.up[1] = -1.0f;
  camera.up[2] = 0.0f;
  camera.fov_y = fov_degrees * 0.01745329251994329577f;
  // A tighter near plane reduces visible clipping when the FPS camera
  // approaches voxel faces; keep the far plane unchanged for world visibility.
  camera.near_z = 0.03f;
  camera.far_z = render_distance;
  ws::ui::r2d::begin(camera);
  ws::ui::r3d::Light3D light = scene_light();
  light.cast_shadows = cast_shadows;
  (void)ws::ui::r3d::set_light(light);
  return camera;
}

namespace {

using ws::world::ChunkLifecycle;

[[nodiscard]] bool make_dirty(Chunk& chunk) {
  if (chunk.state.lifecycle == ChunkLifecycle::kEvictable) {
    (void)ws::world::transition(chunk.state.lifecycle,
                                ChunkLifecycle::kResident);
  }
  if (chunk.state.lifecycle == ChunkLifecycle::kResident ||
      chunk.state.lifecycle == ChunkLifecycle::kReadyToUpload) {
    (void)ws::world::transition(chunk.state.lifecycle,
                                ChunkLifecycle::kDirty);
  }
  return chunk.state.lifecycle == ChunkLifecycle::kDirty ||
         chunk.state.lifecycle == ChunkLifecycle::kMeshing;
}

[[nodiscard]] bool begin_meshing(Chunk& chunk) {
  if (!make_dirty(chunk)) return false;
  if (chunk.state.lifecycle == ChunkLifecycle::kDirty) {
    (void)ws::world::transition(chunk.state.lifecycle,
                                ChunkLifecycle::kMeshing);
  }
  return chunk.state.lifecycle == ChunkLifecycle::kMeshing;
}

void finish_meshing(Chunk& chunk) {
  // A column can have two independent jobs in flight. It leaves Meshing only
  // after the last one integrates; remaining section dirt is authoritative.
  if (chunk.meshing_sections != 0) return;
  if (chunk.state.lifecycle == ChunkLifecycle::kMeshing) {
    (void)ws::world::transition(chunk.state.lifecycle,
                                ChunkLifecycle::kReadyToUpload);
  }
  if (chunk.mesh_dirty_sections != 0) {
    if (chunk.state.lifecycle == ChunkLifecycle::kReadyToUpload) {
      (void)ws::world::transition(chunk.state.lifecycle,
                                  ChunkLifecycle::kDirty);
    }
    chunk.state.mark_dirty(ws::world::DirtyFlag::kMesh);
    return;
  }
  if (chunk.state.lifecycle == ChunkLifecycle::kReadyToUpload) {
    (void)ws::world::transition(chunk.state.lifecycle,
                                ChunkLifecycle::kResident);
    chunk.state.clear_dirty(ws::world::DirtyFlag::kMesh);
  }
}

[[nodiscard]] constexpr std::uint32_t section_bit(int cy) noexcept {
  return 1u << cy;
}

}  // namespace

VoxelRenderer::VoxelRenderer(ws::jobs::JobSystem& jobs)
    : async_mesher_(jobs) {}
VoxelRenderer::~VoxelRenderer() = default;

void VoxelRenderer::set_priority_origin(float x, float z) {
  priority_x_ = x;
  priority_z_ = z;
  async_mesher_.set_priority_origin(x, z);
}

bool VoxelRenderer::request_rebuild_chunk(World& world, int cx, int cy,
                                          int cz) {
  if (cy < 0 || cy >= kVerticalSections) return false;
  Chunk* chunk = world.find_chunk(cx, cz);
  if (chunk == nullptr) return false;
  const std::uint32_t bit = section_bit(cy);
  chunk->mesh_dirty_sections |= bit;
  chunk->state.mark_dirty(ws::world::DirtyFlag::kMesh);
  if (!begin_meshing(*chunk)) return false;
  if (!async_mesher_.request(world, cx, cy, cz)) {
    chunk->meshing_sections &= ~bit;
    finish_meshing(*chunk);
    return false;
  }
  // The snapshot includes every edit up to this point. A later edit sets this
  // section's dirty bit again and makes that Result stale on arrival.
  chunk->mesh_dirty_sections &= ~bit;
  chunk->meshing_sections |= bit;
  if (chunk->mesh_dirty_sections == 0) {
    chunk->state.clear_dirty(ws::world::DirtyFlag::kMesh);
  }
  return true;
}

std::size_t VoxelRenderer::request_dirty(World& world, std::size_t max_jobs) {
  dirty_scratch_.clear();
  world.for_each_chunk([&](int cx, int cz) {
    const Chunk* chunk = world.find_chunk(cx, cz);
    if (chunk == nullptr ||
        chunk->state.lifecycle == ChunkLifecycle::kSaving ||
        chunk->state.lifecycle == ChunkLifecycle::kEvictable) {
      return;
    }
    const std::uint32_t pending =
        chunk->mesh_dirty_sections & ~chunk->meshing_sections;
    for (int cy = 0; cy < kVerticalSections; ++cy) {
      if ((pending & section_bit(cy)) != 0) {
        dirty_scratch_.push_back(SectionCoord{cx, cy, cz});
      }
    }
  });
  const auto distance_sq = [&](SectionCoord address) {
    const float dx = (static_cast<float>(address.x) + 0.5f) *
                         static_cast<float>(kChunkSizeX) - priority_x_;
    const float dz = (static_cast<float>(address.z) + 0.5f) *
                         static_cast<float>(kChunkSizeZ) - priority_z_;
    return dx * dx + dz * dz;
  };
  std::sort(dirty_scratch_.begin(), dirty_scratch_.end(),
            [&](SectionCoord left, SectionCoord right) {
              const float left_d2 = distance_sq(left);
              const float right_d2 = distance_sq(right);
              if (left_d2 != right_d2) return left_d2 < right_d2;
              return left < right;
            });
  std::size_t admitted = 0;
  for (const SectionCoord address : dirty_scratch_) {
    if (admitted >= max_jobs) break;
    if (request_rebuild_chunk(world, address.x, address.y, address.z)) {
      ++admitted;
    }
  }
  return admitted;
}

bool VoxelRenderer::upload_result(
    int cx, int cy, int cz, const std::vector<CpuMeshData>& tiles,
    perf::FrameTimings* timings) {
  const auto upload_start = std::chrono::steady_clock::now();
  std::uint64_t upload_bytes = 0;
  const auto finish_upload = [&]() {
    if (timings != nullptr) {
      timings->upload_ms += perf::ms_since(upload_start);
      timings->upload_bytes += upload_bytes;
    }
  };
  const auto note_growth = [timings]() {
    if (timings != nullptr) ++timings->upload_capacity_growths;
  };

  // Keep both the CPU conversion buffers and the atomic GPU replacement
  // staging alive across edits. create_voxel_mesh consumes/copies this data
  // before returning, so one reusable buffer is sufficient for each tile.
  if (replacement_scratch_.capacity() < tiles.size()) {
    replacement_scratch_.reserve(tiles.size());
    note_growth();
  }
  replacement_scratch_.clear();

  // Reserve the final destination before creating GPU resources. Once all
  // creates succeed, committing the replacement cannot reallocate.
  if (chunk_meshes_.capacity() < chunk_meshes_.size() + tiles.size()) {
    chunk_meshes_.reserve(chunk_meshes_.size() + tiles.size());
    note_growth();
  }

  const auto discard_replacement = [this]() {
    for (const ChunkMesh& chunk : replacement_scratch_) {
      if (chunk.mesh.id != 0u)
        (void)ws::ui::r3d::destroy_voxel_mesh(chunk.mesh);
    }
    replacement_scratch_.clear();
  };

  for (std::size_t tile = 0; tile < tiles.size(); ++tile) {
    const CpuMeshData& cpu = tiles[tile];
    if (cpu.vertices.empty()) continue;

    upload_scratch_.vertices.clear();
    upload_scratch_.indices.clear();
    if (upload_scratch_.vertices.capacity() < cpu.vertices.size()) {
      upload_scratch_.vertices.reserve(cpu.vertices.size());
      note_growth();
    }
    if (upload_scratch_.indices.capacity() < cpu.indices.size()) {
      upload_scratch_.indices.reserve(cpu.indices.size());
      note_growth();
    }

    auto packed = pack_voxel_mesh(cpu, {cx, cy, cz},
                                  static_cast<std::uint8_t>(tile));
    if (!packed.has_value()) {
      ws::core::log_error(packed.error());
      discard_replacement();
      finish_upload();
      return false;  // Keep the previous complete chunk visible.
    }
    upload_scratch_.vertices.assign(packed->vertices.begin(),
                                    packed->vertices.end());
    upload_scratch_.indices = std::move(packed->indices);

    upload_bytes +=
        static_cast<std::uint64_t>(upload_scratch_.vertices.size()) *
            sizeof(ws::ui::r3d::VoxelVertex) +
        static_cast<std::uint64_t>(upload_scratch_.indices.size()) *
            sizeof(std::uint32_t);

    const auto mesh = ws::ui::r3d::create_voxel_mesh(upload_scratch_);
    if (!mesh.has_value()) {
      ws::core::log_error(mesh.error());
      discard_replacement();
      finish_upload();
      return false;  // Keep the previous complete chunk visible.
    }

    replacement_scratch_.push_back(ChunkMesh{
        cx, cy, cz, static_cast<int>(tile), *mesh,
        static_cast<std::uint32_t>(upload_scratch_.indices.size())});
  }

  // Atomic commit: only retire old GPU meshes after every replacement
  // succeeded. The CPU staging vectors remain allocated for the next edit.
  for (auto it = chunk_meshes_.begin(); it != chunk_meshes_.end();) {
    if (it->cx == cx && it->cy == cy && it->cz == cz) {
      if (it->mesh.id != 0u)
        (void)ws::ui::r3d::destroy_voxel_mesh(it->mesh);
      it = chunk_meshes_.erase(it);
    } else {
      ++it;
    }
  }
  chunk_meshes_.insert(
      chunk_meshes_.end(),
      std::make_move_iterator(replacement_scratch_.begin()),
      std::make_move_iterator(replacement_scratch_.end()));
  replacement_scratch_.clear();
  finish_upload();
  return true;
}

void VoxelRenderer::process_completed(World& world, std::size_t max_jobs,
                                      perf::FrameTimings* timings) {
  std::size_t count = 0;
  world.for_each_chunk([&](int cx, int cz) {
    Chunk* chunk = world.find_chunk(cx, cz);
    if (chunk == nullptr) return;
    for (int cy = 0; cy < kVerticalSections && count < max_jobs; ++cy) {
      const std::uint32_t bit = section_bit(cy);
      float mesh_ms = 0.0f;
      std::uint32_t vertices = 0;
      std::uint32_t indices = 0;
      if (!async_mesher_.take_completed(cx, cy, cz, cpu_mesh_scratch_,
                                        mesh_ms, vertices, indices)) {
        // A consumed failure/cancellation, or admission displacement, leaves
        // no handle. Its section still owes geometry and can be rescheduled.
        if ((chunk->meshing_sections & bit) != 0 &&
            !async_mesher_.has_job(cx, cy, cz)) {
          chunk->meshing_sections &= ~bit;
          chunk->mesh_dirty_sections |= bit;
          finish_meshing(*chunk);
        }
        continue;
      }
      ++count;  // one bounded completion integration, including a stale Result
      if (timings != nullptr) {
        timings->cpu_mesh_ms += mesh_ms;
        timings->mesh_vertices += vertices;
        timings->mesh_indices += indices;
        ++timings->mesh_jobs;
      }
      chunk->meshing_sections &= ~bit;
      if ((chunk->mesh_dirty_sections & bit) != 0) {
        // An edit landed after this job's snapshot. Do not upload old geometry.
        finish_meshing(*chunk);
        continue;
      }
      if (!upload_result(cx, cy, cz, cpu_mesh_scratch_, timings)) {
        chunk->mesh_dirty_sections |= bit;
      }
      finish_meshing(*chunk);
    }
  });
}

void VoxelRenderer::rebuild_chunk(World& world, int cx, int cy, int cz,
                                  perf::FrameTimings* timings) {
  if (cy < 0 || cy >= kVerticalSections) return;
  Chunk* chunk = world.find_chunk(cx, cz);
  if (chunk == nullptr) return;
  // No old async answer for this section may overwrite the synchronous mesh.
  async_mesher_.unload(cx, cy, cz);
  if (!begin_meshing(*chunk)) return;
  const std::uint32_t bit = section_bit(cy);
  chunk->meshing_sections |= bit;
  chunk->mesh_dirty_sections &= ~bit;
  const auto mesh_start = std::chrono::steady_clock::now();
  world.build_chunk_meshes(cx, cy, cz, cpu_mesh_scratch_);
  if (timings != nullptr) {
    timings->cpu_mesh_ms += perf::ms_since(mesh_start);
    for (const CpuMeshData& tile : cpu_mesh_scratch_) {
      timings->mesh_vertices += tile.vertices.size();
      timings->mesh_indices += tile.indices.size();
    }
    ++timings->mesh_jobs;
  }
  chunk->meshing_sections &= ~bit;
  if (!upload_result(cx, cy, cz, cpu_mesh_scratch_, timings)) {
    chunk->mesh_dirty_sections |= bit;
  }
  finish_meshing(*chunk);
}

void VoxelRenderer::rebuild_all(World& world,
                                perf::FrameTimings* timings) {
  // The loaded set, in the directory's own order - the same walk the
  // fixed extent's row-major loops did, so a rebuilt caller sees no
  // reordering.
  destroy_all();
  world.for_each_chunk([&](int cx, int cz) {
    for (int cy = 0; cy < kVerticalSections; ++cy) {
      rebuild_chunk(world, cx, cy, cz, timings);
    }
  });
}

void VoxelRenderer::unload_chunk(int cx, int cz) {
  async_mesher_.unload(cx, cz);
  for (auto it = chunk_meshes_.begin(); it != chunk_meshes_.end();) {
    if (it->cx == cx && it->cz == cz) {
      if (it->mesh.id != 0u) (void)ws::ui::r3d::destroy_voxel_mesh(it->mesh);
      it = chunk_meshes_.erase(it);
    } else {
      ++it;
    }
  }
}

void VoxelRenderer::destroy_all() {
  async_mesher_.clear();
  for (const ChunkMesh& chunk : chunk_meshes_)
    if (chunk.mesh.id != 0u) (void)ws::ui::r3d::destroy_voxel_mesh(chunk.mesh);
  chunk_meshes_.clear();
  replacement_scratch_.clear();
  // Retain CPU geometry and upload staging capacities for later rebuilds.
}

// Rebuilds the per-frame visibility scratch. There is no fixed slot grid
// any more (the loaded set is sparse and unbounded), so instead of
// indexing an array by chunk slot each mesh records its own chunk's
// answer. A chunk's tile meshes occupy one contiguous run, so one AABB
// test still covers them all.
void VoxelRenderer::refresh_frustum(const culling::Frustum& frustum) const {
  visibility_.assign(chunk_meshes_.size(), FrameVisibility{});
  counted_.assign(chunk_meshes_.size(), false);
  bool have_run = false;
  int run_cx = 0;
  int run_cy = 0;
  int run_cz = 0;
  std::size_t run_start = 0;
  for (std::size_t i = 0; i < chunk_meshes_.size(); ++i) {
    const ChunkMesh& chunk = chunk_meshes_[i];
    if (!have_run || chunk.cx != run_cx || chunk.cy != run_cy ||
        chunk.cz != run_cz) {
      have_run = true;
      run_cx = chunk.cx;
      run_cy = chunk.cy;
      run_cz = chunk.cz;
      run_start = i;
      const float x0 = static_cast<float>(run_cx * kChunkSizeX);
      const float y0 = static_cast<float>(run_cy * kChunkSizeY);
      const float z0 = static_cast<float>(run_cz * kChunkSizeZ);
      const float rmin[3] = {
          x0, -(y0 + static_cast<float>(kChunkSizeY)),
          -(z0 + static_cast<float>(kChunkSizeZ))};
      const float rmax[3] = {x0 + static_cast<float>(kChunkSizeX), -y0, -z0};
      visibility_[i].in_frustum = culling::aabb_visible(frustum, rmin, rmax);
    } else {
      visibility_[i].in_frustum = visibility_[run_start].in_frustum;
    }
    visibility_[i].run = run_start;
  }
}

void draw_world(const VoxelRenderer& renderer,
                const std::array<ws::ui::r2d::Texture, atlas::kTileCount>&
                    tile_textures,
                const ws::ui::r2d::Camera3D& camera, float aspect,
                perf::Counters* counters, bool cast_shadows,
                 bool receive_shadows) {
  // Leaves use binary cut-out alpha; glass and ice share a cut-out
  // resource-pack tile. Draw opaque geometry first, then these materials
  // with depth testing enabled but depth writes disabled.
  const int leaves_tile =
      atlas::kTileFor[static_cast<std::size_t>(Block::leaves)][0];
  const int glass_tile =
      atlas::kTileFor[static_cast<std::size_t>(Block::glass)][0];
  const auto is_alpha_tile = [&](int tile) {
    return tile == leaves_tile || tile == glass_tile;
  };
  const culling::Frustum fr = culling::extract_frustum(
      camera.eye, camera.target, camera.up, camera.fov_y, aspect,
      camera.near_z, camera.far_z);
  // Compute frustum visibility once per chunk, not once per material mesh.
  // A chunk may own several tile meshes, all sharing the same AABB test.
  renderer.refresh_frustum(fr);

  if (counters != nullptr) {
    counters->draw_calls = 0;
    counters->triangles = 0;
    counters->chunk_vis = 0;
    counters->meshes = static_cast<std::uint32_t>(
        renderer.chunk_meshes().size());
  }

  const std::vector<VoxelRenderer::FrameVisibility>& visibility =
      renderer.frame_visibility();
  std::vector<bool>& counted = renderer.counted_scratch();

  const auto chunk_visible = [&](std::size_t index) {
    return visibility[index].in_frustum;
  };

  const auto draw_chunk = [&](const VoxelRenderer::ChunkMesh& chunk,
                              std::size_t index, bool foliage) {
    if (chunk.index_count == 0) {
      return;
    }
    if (counters != nullptr) {
      ++counters->draw_calls;
      counters->triangles += chunk.index_count / 3;
      // One count per chunk, across both draw passes.
      const std::size_t run = visibility[index].run;
      if (!counted[run]) {
        counted[run] = true;
        ++counters->chunk_vis;
      }
    }

    ws::ui::r3d::Transform3D transform{};
    const auto origin = section_render_min({chunk.cx, chunk.cy, chunk.cz});
    transform.translation[0] = origin[0];
    transform.translation[1] = origin[1];
    transform.translation[2] = origin[2];
    ws::ui::r3d::MeshMaterial material;
    material.texture =
        chunk.tile >= 0 && chunk.tile < atlas::kTileCount
            ? tile_textures[static_cast<std::size_t>(chunk.tile)]
            : ws::ui::r2d::Texture{};
    material.tint = ws::ui::r2d::rgba(255, 255, 255);
    material.casts_shadow = cast_shadows;
    material.receives_shadow = receive_shadows;
    if (foliage) {
      material.depth_write = false;
      // The shadow pass has no alpha-tested fragment stage; don't cast
      // solid rectangular cut-out cards' shadows.
      material.casts_shadow = false;
    }
    ws::ui::r3d::draw_voxel_mesh(chunk.mesh, transform, material);
  };

  const std::vector<VoxelRenderer::ChunkMesh>& meshes =
      renderer.chunk_meshes();

  // Pass 1: all opaque terrain, in its normal chunk order.
  for (std::size_t index = 0; index < meshes.size(); ++index) {
    const VoxelRenderer::ChunkMesh& chunk = meshes[index];
    if (chunk.index_count != 0 && !is_alpha_tile(chunk.tile) &&
        chunk_visible(index)) {
      draw_chunk(chunk, index, false);
    }
  }

  // Pass 2: cut-out materials, far-to-near by chunk center. At most two
  // alpha tile meshes (leaves and glass/ice) can belong to each chunk,
  // but the loaded set has no fixed size, so the bound is gone and the
  // buffer's capacity is what survives between frames.
  std::vector<VoxelRenderer::AlphaEntry>& alpha = renderer.alpha_scratch();
  alpha.clear();
  for (std::size_t index = 0; index < meshes.size(); ++index) {
    const VoxelRenderer::ChunkMesh& chunk = meshes[index];
    if (chunk.index_count != 0 && is_alpha_tile(chunk.tile) &&
        chunk_visible(index)) {
      alpha.push_back(VoxelRenderer::AlphaEntry{&chunk, index});
    }
  }
  const auto distance_sq = [&](const VoxelRenderer::ChunkMesh* chunk) {
    const float dx = static_cast<float>(chunk->cx * kChunkSizeX) +
                     0.5f * static_cast<float>(kChunkSizeX) - camera.eye[0];
    const float dy = -static_cast<float>(chunk->cy * kChunkSizeY) -
                     0.5f * static_cast<float>(kChunkSizeY) - camera.eye[1];
    const float dz = -static_cast<float>(chunk->cz * kChunkSizeZ) -
                     0.5f * static_cast<float>(kChunkSizeZ) - camera.eye[2];
    return dx * dx + dy * dy + dz * dz;
  };
  std::sort(alpha.begin(), alpha.end(),
            [&](const VoxelRenderer::AlphaEntry& a,
                const VoxelRenderer::AlphaEntry& b) {
              return distance_sq(a.mesh) > distance_sq(b.mesh);
            });
  for (const VoxelRenderer::AlphaEntry& entry : alpha) {
    draw_chunk(*entry.mesh, entry.index, true);
  }
}

}  // namespace voxel