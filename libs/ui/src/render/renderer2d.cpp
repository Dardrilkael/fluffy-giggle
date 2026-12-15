#include "render/renderer2d.h"

#include <algorithm>
#include <array>
#include <climits>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>

#include "text/default_font.h"
#include "text/font.h"

#include <ws/image/image.hpp>
#include <ws/core/log.hpp>

namespace ws::ui::r2d {

namespace {

// TL, TR, BR, BL - matches the shared index pattern (0,1,2 / 2,3,0).
constexpr float kQuadUV[4][2] = {
    {0.0f, 0.0f},  // TL
    {1.0f, 0.0f},  // TR
    {1.0f, 1.0f},  // BR
    {0.0f, 1.0f},  // BL
};

}  // namespace

// --- Renderer2D: shell plumbing --------------------------------------------

void Renderer2D::frame_begin(float fb_width, float fb_height) {
    fb_width_ = fb_width;
    fb_height_ = fb_height;
    batch_.begin_frame();
    commands_.clear();  // capacity kept - the frame reuses the arena
    mesh_commands_.clear();  // the mesh path's sibling arena, same rule
    mesh_chunk_marks_.clear();
    point_lights_.clear();  // lights are frame-scoped, like the draws
    // The epochs restart at 1, so the snapshots go with them. Capacity
    // kept, like every per-frame arena here.
    frame_cameras_.clear();
    current_epoch_ = 0;
    current_layer_ = 0;  // layers never leak across frames either
    camera_stashed_ = false;
    current_perspective_ = false;
    clip_depth_ = 0;  // clips never leak across frames
    frame_active_ = true;
    warned_mask_ = 0;
}

void Renderer2D::frame_end() {
    frame_active_ = false;
    // The mesh commands ride the SAME (layer, epoch) stable sort as the
    // quad commands, and are WOVEN into the quad replay below: a mesh
    // draw is a hard boundary in the chunk list (BatchCore::barrier), and
    // mesh_chunk_marks_ records where. Sorting them here keeps frame_end
    // the single ordering authority.
    std::stable_sort(mesh_commands_.begin(), mesh_commands_.end(),
                     [](const MeshCommand& a, const MeshCommand& b) {
                         if (a.sort_layer != b.sort_layer) {
                             return a.sort_layer < b.sort_layer;
                         }
                         return a.camera_epoch < b.camera_epoch;
                     });
    mesh_chunk_marks_.assign(mesh_commands_.size(), 0u);
    // Captured before the empty check: the replay clears commands_, and
    // stats() reports what the app recorded whatever the replay did.
    const std::uint32_t command_count =
        static_cast<std::uint32_t>(commands_.size());
    if (commands_.empty() && mesh_commands_.empty()) {
        last_stats_ = Stats{};  // a frame that recorded nothing
        return;
    }
    // Layer first (the explicit z escape hatch), then begin() block. Stable,
    // so within one layer+epoch draws replay in the exact order the app
    // recorded them - real painter's order. Clip is deliberately NOT a
    // sort key: sorting by clip VALUES made overlapping panels with
    // different clips swap z-order whenever the rects compared backwards.
    // Instead the replay below splits chunks wherever the clip changes in
    // record order - the scissor still gets its own chunk, without the
    // reordering. Material (texture) is not a sort key either - the
    // 32-slot table already lets one chunk hold many textures, so sorting
    // by it bought nothing but reordered overlapping draws that share a
    // layer/epoch and differ in texture (a button's face vs. its label).
    std::stable_sort(commands_.begin(), commands_.end(),
                     [](const DrawCommand& a, const DrawCommand& b) {
                         if (a.sort_layer != b.sort_layer) {
                             return a.sort_layer < b.sort_layer;
                         }
                         return a.camera_epoch < b.camera_epoch;
                     });

    // Replay: a segment opens per begin() block AND per clip change - both
    // are hard chunk boundaries (one VP and one scissor per chunk). Within
    // a segment the block's 32-slot texture table absorbs material variety,
    // so material changes never split. Runs of the same block (same camera,
    // different layers) share the segment - their sorted vertex order
    // already paints correctly.
    //
    // The mesh weave: the two sorted lists are merged by (layer, epoch). A
    // mesh whose key is <= the next quad's is woven in FIRST - on a tie
    // the mesh draws before the billboards of its own layer+epoch, so
    // blended quads (labels, particles) composite over the opaque
    // geometry rather than under it. Weaving = BatchCore::barrier() (the
    // quads before and after can never share a chunk, even with an
    // identical camera and clip) + the chunk count recorded as the mesh's
    // mark: the flush draws it after chunks [0, mark), before chunk mark.
    std::uint32_t open_epoch = 0;  // 0 never matches a recorded block
    float open_clip[4] = {batch::kFullClip[0], batch::kFullClip[1],
                          batch::kFullClip[2], batch::kFullClip[3]};
    std::size_t next_mesh = 0;
    const auto weave_meshes_through = [&](std::uint32_t layer,
                                          std::uint32_t epoch) {
        while (next_mesh < mesh_commands_.size()) {
            const MeshCommand& mesh = mesh_commands_[next_mesh];
            if (mesh.sort_layer > layer ||
                (mesh.sort_layer == layer && mesh.camera_epoch > epoch)) {
                break;
            }
            batch_.barrier();
            mesh_chunk_marks_[next_mesh] = batch_.chunk_count();
            open_epoch = 0;  // the next quad opens a fresh segment
            ++next_mesh;
        }
    };
    for (const DrawCommand& cmd : commands_) {
        weave_meshes_through(cmd.sort_layer, cmd.camera_epoch);
        bool clip_changed = false;
        for (int i = 0; i < 4; ++i) {
            clip_changed = clip_changed || cmd.clip[i] != open_clip[i];
        }
        if (cmd.camera_epoch != open_epoch || clip_changed) {
            batch_.close_segment();
            // The block's snapshot picks the camera half: a perspective
            // block replays through camera_vp3d and flags its chunks
            // depth-tested (the flush's per-chunk pipeline bind), a 2D
            // block through camera_vp with the flag off. The kind only
            // ever changes at an epoch boundary - one begin() block is
            // one kind - so it never splits a segment by itself.
            const CameraSnapshot& snap =
                frame_cameras_[cmd.camera_epoch - 1];
            const batch::Mat4 vp =
                snap.perspective
                    ? batch::camera_vp3d(snap.camera3d, fb_width_, fb_height_)
                    : batch::camera_vp(snap.camera, fb_width_, fb_height_);
            batch_.open_segment(vp, cmd.clip, snap.perspective);
            open_epoch = cmd.camera_epoch;
            for (int i = 0; i < 4; ++i) {
                open_clip[i] = cmd.clip[i];
            }
        }
        float color[4][4];
        for (int i = 0; i < 4; ++i) {
            batch::unpack_rgba(cmd.color[i], color[i]);
        }
        if (cmd.radius > 0.0f) {
            // draw_rounded_quad's SDF form: one quad, no texture slot -
            // the batch packs the radius into a negative tex_index.
            (void)batch_.push_rounded_quad(cmd.pos, cmd.uv, color[0],
                                            cmd.radius);
        } else {
            // The SLOT, not the full id: the batch's tables (chunk
            // tables, the bindless tex_index) key on registry slots, and
            // record() already proved the id's generation. Per-corner
            // colors ride the vcol push (identical rows for the plain
            // draws - the same vertices push_quad would have built).
            // Glyph quads carry their band's flag: the coverage flag
            // for bitmap text (the contrast curve), the SDF flag for
            // distance-field text (the analytic ramp + the curve).
            const batch::GlyphMode glyph =
                cmd.text ? batch::GlyphMode::coverage
                : cmd.text_sdf ? batch::GlyphMode::sdf
                               : batch::GlyphMode::none;
            (void)batch_.push_quad_vcol(cmd.pos, cmd.uv, color,
                                        cmd.texture.id & kSlotMask, glyph);
        }
    }
    // Meshes sorting after the last quad (or every mesh, in a frame with
    // no quads at all).
    weave_meshes_through(UINT32_MAX, UINT32_MAX);
    batch_.close_segment();
    commands_.clear();
    // The frame's accounting, for stats(): captured now that the whole
    // replay has run (the counts are only complete here). The registry
    // and tier fields fill in at call time, on the device half.
    last_stats_ = Stats{};
    last_stats_.commands = command_count;
    last_stats_.quads =
        static_cast<std::uint32_t>(batch_.vertices().size() / 4);
    last_stats_.chunks = batch_.chunk_count();
    last_stats_.vertices =
        static_cast<std::uint32_t>(batch_.vertices().size());
    last_stats_.dropped_quads = batch_.dropped_quads();
    last_stats_.mesh_draws =
        static_cast<std::uint32_t>(mesh_commands_.size());
    for (const MeshCommand& mesh : mesh_commands_) {
        last_stats_.mesh_triangles += mesh.index_count / 3;
    }
    // Warn once per frame with the frame's FINAL drop totals - the counts
    // are only complete after the whole replay, so the warn lives here,
    // not inside the loop.
    if (batch_.dropped_quads() > 0) {
        warn_caps();
    }
}

void Renderer2D::frame_drop() {
    frame_active_ = false;
    camera_stashed_ = false;
    current_perspective_ = false;
    current_layer_ = 0;
    clip_depth_ = 0;
    commands_.clear();
    mesh_commands_.clear();  // a mesh draw never outlives its frame either
    mesh_chunk_marks_.clear();
    point_lights_.clear();
    frame_cameras_.clear();
    batch_.begin_frame();
    last_stats_ = Stats{};  // an abandoned frame renders nothing
}

// --- Renderer2D: guards -----------------------------------------------------

bool Renderer2D::accept(const char* what) {
    if (frame_active_) {
        return true;
    }
    warn_drop(what);
    return false;
}

void Renderer2D::warn_drop(const char* what) {
    if (warned_mask_ & kWarnDrop) {
        return;
    }
    warned_mask_ |= kWarnDrop;
    ws::core::warn("ui: r2d::{} dropped - draws are only valid inside "
                   "on_update(), within a begin()/end() block",
                   what);
}

void Renderer2D::warn_kind(const char* what) {
    if (warned_mask_ & kWarnKindMismatch) {
        return;
    }
    warned_mask_ |= kWarnKindMismatch;
    ws::core::warn("ui: r2d::{} dropped - 3D draws are only valid inside a "
                   "begin(Camera3D) block",
                   what);
}

void Renderer2D::warn_caps() {
    if (warned_mask_ & kWarnCaps) {
        return;
    }
    warned_mask_ |= kWarnCaps;
    // M9: chunks and vertices grow on demand, so the only drop left is a
    // quad pushed with no open segment - push_quad with a segment always
    // appends.
    ws::core::warn("ui: r2d dropped {} quad(s) - a draw with no open "
                   "segment (outside any begin()/end() block); capacity "
                   "itself grows on demand",
                   batch_.dropped_quads());
}

void Renderer2D::warn_unknown_texture(uint32_t id) {
    if (warned_mask_ & kWarnUnknownTexture) {
        return;
    }
    warned_mask_ |= kWarnUnknownTexture;
    ws::core::warn("ui: r2d draw with unknown or destroyed texture id {} - "
                   "rendered white",
                   id);
}

void Renderer2D::warn_sprite(const Sprite& sprite) {
    if (warned_mask_ & kWarnSprite) {
        return;
    }
    warned_mask_ |= kWarnSprite;
    ws::core::warn("ui: r2d sprite (page {}, index {}) is unknown - rendered "
                   "white",
                   sprite.page, sprite.index);
}

// --- Renderer2D: app-facing entry points -----------------------------------

void Renderer2D::stash_camera(const Camera2D& camera) {
    ++current_epoch_;
    current_perspective_ = false;  // this block records the 2D kind
    camera_stashed_ = true;
    // The block's snapshot: its commands replay through
    // frame_cameras_[epoch - 1]. current_epoch_ was just bumped, so the
    // push lands exactly on this epoch's slot.
    frame_cameras_.push_back(CameraSnapshot{camera, Camera3D{}, false});
}

void Renderer2D::stash_camera(const Camera3D& camera) {
    ++current_epoch_;
    current_camera3d_ = camera;
    current_perspective_ = true;  // this block records the perspective kind
    camera_stashed_ = true;
    frame_cameras_.push_back(CameraSnapshot{Camera2D{}, camera, true});
}

void Renderer2D::record(const char* what, const float (&pos)[4][3],
                        const float (&uv)[4][2], std::uint32_t color,
                        Texture texture, float radius, bool text,
                        bool text_sdf) {
    if (!camera_stashed_) {
        warn_drop(what);  // outside any begin()/end() block
        return;
    }
    // Unknown or stale ids render white: the id is generation-counted
    // (gen << kGenShift | slot), so a destroyed handle - or one whose
    // slot a later load reused - fails the generation check exactly
    // like a garbage index, and none of them may reach the descriptor
    // write at flush time (out of bounds, or the wrong image). Clamped
    // here, at record time, before the command exists. Only while a
    // registry exists (init() puts white at index 0 before any frame):
    // headless there is nothing to index and no flush, so synthetic ids
    // pass through untouched - the CPU-side tests rely on exactly that.
    if (!textures_.empty() && texture.id != 0) {
        const std::uint32_t slot = texture.id & kSlotMask;
        const std::uint32_t gen = (texture.id >> kGenShift) & kGenMask;
        if (slot >= textures_.size() ||
            textures_[slot].generation != gen) {
            warn_unknown_texture(texture.id);
            texture = Texture{};
        }
    }
    DrawCommand cmd;
    cmd.sort_layer = current_layer_;
    // The camera rides the epoch: frame_end replays this command through
    // frame_cameras_[camera_epoch - 1], not through a copy of the camera
    // embedded in the command.
    cmd.camera_epoch = current_epoch_;
    cmd.texture = texture;
    cmd.color[0] = color;
    cmd.color[1] = color;
    cmd.color[2] = color;
    cmd.color[3] = color;
    cmd.radius = radius;
    cmd.text = text;
    cmd.text_sdf = text_sdf;
    const float* clip = active_clip();
    for (int i = 0; i < 4; ++i) {
        cmd.clip[i] = clip[i];
        cmd.pos[i][0] = pos[i][0];
        cmd.pos[i][1] = pos[i][1];
        cmd.pos[i][2] = pos[i][2];
        cmd.uv[i][0] = uv[i][0];
        cmd.uv[i][1] = uv[i][1];
    }
    commands_.push_back(cmd);
}

void Renderer2D::record_vcol(const char* what, const float (&pos)[4][3],
                             const float (&uv)[4][2], const float (&rgba)[4][4],
                             Texture texture, bool text) {
    if (!camera_stashed_) {
        warn_drop(what);  // outside any begin()/end() block
        return;
    }
    // Same generation check as record(): a stale handle must never reach
    // the descriptor write at flush time.
    if (!textures_.empty() && texture.id != 0) {
        const std::uint32_t slot = texture.id & kSlotMask;
        const std::uint32_t gen = (texture.id >> kGenShift) & kGenMask;
        if (slot >= textures_.size() || textures_[slot].generation != gen) {
            warn_unknown_texture(texture.id);
            texture = Texture{};
        }
    }
    DrawCommand cmd;
    cmd.sort_layer = current_layer_;
    cmd.camera_epoch = current_epoch_;
    cmd.texture = texture;
    cmd.text = text;
    for (int i = 0; i < 4; ++i) {
        // Clamp then pack: the tessellator's weighted blends may overshoot
        // [0, 1] by an epsilon, and a negative float would pack garbage.
        float r = rgba[i][0];
        float g = rgba[i][1];
        float b = rgba[i][2];
        float a = rgba[i][3];
        r = r < 0.0f ? 0.0f : (r > 1.0f ? 1.0f : r);
        g = g < 0.0f ? 0.0f : (g > 1.0f ? 1.0f : g);
        b = b < 0.0f ? 0.0f : (b > 1.0f ? 1.0f : b);
        a = a < 0.0f ? 0.0f : (a > 1.0f ? 1.0f : a);
        cmd.color[i] = (std::uint32_t(r * 255.0f + 0.5f) << 24) |
                       (std::uint32_t(g * 255.0f + 0.5f) << 16) |
                       (std::uint32_t(b * 255.0f + 0.5f) << 8) |
                       std::uint32_t(a * 255.0f + 0.5f);
    }
    const float* clip = active_clip();
    for (int i = 0; i < 4; ++i) {
        cmd.clip[i] = clip[i];
        cmd.pos[i][0] = pos[i][0];
        cmd.pos[i][1] = pos[i][1];
        cmd.pos[i][2] = pos[i][2];
        cmd.uv[i][0] = uv[i][0];
        cmd.uv[i][1] = uv[i][1];
    }
    commands_.push_back(cmd);
}

void Renderer2D::begin_screen() {
    if (!accept("begin")) {
        return;
    }
    // Top-left origin: center the default camera on the extent midpoint.
    const Camera2D screen{fb_width_ * 0.5f, fb_height_ * 0.5f, 0.0f, 1.0f};
    stash_camera(screen);
}

void Renderer2D::begin(const Camera2D& camera) {
    if (!accept("begin")) {
        return;
    }
    stash_camera(camera);
}

void Renderer2D::begin(const Camera3D& camera) {
    if (!accept("begin")) {
        return;
    }
    stash_camera(camera);
}

void Renderer2D::end() {
    if (!accept("end")) {
        return;
    }
    camera_stashed_ = false;  // draws after end() drop until the next begin()
}

void Renderer2D::set_layer(std::uint32_t layer) {
    if (!accept("set_layer")) {
        return;
    }
    current_layer_ = layer;
}

bool Renderer2D::clip_stack_full(int depth) {
    if (depth < kMaxClipDepth) {
        return false;
    }
    if (!clip_overflow_warned_) {
        clip_overflow_warned_ = true;
        ws::core::warn("ui: r2d clip stack clamped at {} - deeper clips stop "
                       "shrinking (push/pop stays balanced)",
                       kMaxClipDepth);
    }
    return true;
}

const float* Renderer2D::active_clip() const {
    if (clip_depth_ == 0) {
        return batch::kFullClip;
    }
    // Past the overflow clamp the slot stops deepening - the same policy
    // as the gui stacks, so overflowed scopes derive from the deepest
    // real clip.
    const int slot = std::min(clip_depth_, kMaxClipDepth) - 1;
    return clip_stack_[slot];
}

void Renderer2D::push_clip(float x, float y, float width, float height) {
    if (!accept("push_clip")) {
        return;
    }
    if (clip_stack_full(clip_depth_)) {
        ++clip_depth_;  // balanced with the matching pop_clip()
        return;
    }
    const float* top = active_clip();
    float* slot = clip_stack_[clip_depth_];
    if (std::isfinite(x) && std::isfinite(y) && std::isfinite(width) &&
        std::isfinite(height)) {
        // Intersect with the active clip: nesting always shrinks. The
        // !(> 0) form normalizes empty, inverted and negative extents to
        // a degenerate rect - the clip-change comparison must never see a
        // NaN, and an empty clip means "render nothing", which is the
        // only safe meaning for such input.
        const float left = std::max(x, top[0]);
        const float upper = std::max(y, top[1]);
        const float right = std::min(x + width, top[0] + top[2]);
        const float lower = std::min(y + height, top[1] + top[3]);
        slot[0] = left;
        slot[1] = upper;
        slot[2] = right > left ? right - left : 0.0f;
        slot[3] = lower > upper ? lower - upper : 0.0f;
    } else {
        slot[0] = 0.0f;
        slot[1] = 0.0f;
        slot[2] = 0.0f;  // non-finite input clips everything
        slot[3] = 0.0f;
    }
    ++clip_depth_;
}

void Renderer2D::pop_clip() {
    if (!accept("pop_clip")) {
        return;
    }
    if (clip_depth_ > 0) {
        --clip_depth_;  // popping an empty stack is the documented no-op
    }
}

void Renderer2D::push_clip_escape(float x, float y, float width,
                                  float height) {
    if (!accept("push_clip_escape")) {
        return;
    }
    if (clip_stack_full(clip_depth_)) {
        ++clip_depth_;  // balanced with the matching pop_clip()
        return;
    }
    float* slot = clip_stack_[clip_depth_];
    if (std::isfinite(x) && std::isfinite(y) && std::isfinite(width) &&
        std::isfinite(height)) {
        // NO intersect with the active clip: the escape REPLACES the top
        // for everything recorded until the matching pop, so an overlay
        // draws past the panel it floats over. The same !(> 0)
        // normalization as push_clip - the clip-change comparison must
        // never see a NaN, and an empty clip means "render nothing".
        slot[0] = x;
        slot[1] = y;
        slot[2] = width > 0.0f ? width : 0.0f;
        slot[3] = height > 0.0f ? height : 0.0f;
    } else {
        slot[0] = 0.0f;
        slot[1] = 0.0f;
        slot[2] = 0.0f;  // non-finite input clips everything
        slot[3] = 0.0f;
    }
    ++clip_depth_;
}

void Renderer2D::draw_quad(float x, float y, float w, float h,
                           std::uint32_t color, Texture texture,
                           float rotation) {
    if (!accept("draw_quad")) {
        return;
    }
    float pos[4][3];
    batch::quad_corners(x, y, w, h, rotation, pos);
    record("draw_quad", pos, kQuadUV, color, texture);
}

void Renderer2D::draw_quad(float x, float y, float z, float w, float h,
                           std::uint32_t color, Texture texture) {
    if (!accept("draw_quad")) {
        return;
    }
    if (!camera_stashed_) {
        warn_drop("draw_quad");  // outside any begin()/end() block
        return;
    }
    if (!current_perspective_) {
        warn_kind("draw_quad");  // a 2D block is open: the wrong kind
        return;
    }
    // Billboard: CENTER-anchored at (x, y, z), w/h world units along the
    // camera's screen axes. The basis is recomputed per draw - it is a
    // handful of cross products, nothing next to the record itself.
    float pos[4][3];
    batch::billboard_corners(x, y, z, w, h,
                             batch::camera_basis(current_camera3d_), pos);
    record("draw_quad", pos, kQuadUV, color, texture);
}

void Renderer2D::draw_mesh(r3d::Mesh mesh, const r3d::Transform3D& transform,
                           const r3d::MeshMaterial& material) {
    draw_mesh_entry(mesh, MeshFormat::generic, transform, material,
                    "r3d::draw_mesh");
}

void Renderer2D::draw_voxel_mesh(r3d::VoxelMesh mesh,
                                 const r3d::Transform3D& transform,
                                 const r3d::MeshMaterial& material) {
    draw_mesh_entry(r3d::Mesh{mesh.id}, MeshFormat::voxel, transform, material,
                    "r3d::draw_voxel_mesh");
}

void Renderer2D::draw_mesh_entry(r3d::Mesh mesh, MeshFormat expected,
                                 const r3d::Transform3D& transform,
                                 const r3d::MeshMaterial& material,
                                 const char* operation) {
    // The 3D billboard rule verbatim, one gate ladder: no active frame,
    // no open block, a 2D block, a dead handle, a degenerate transform -
    // each warns once per frame and records nothing.
    if (!accept(operation)) {
        return;
    }
    if (!camera_stashed_) {
        warn_drop(operation);  // outside any begin()/end() block
        return;
    }
    if (!current_perspective_) {
        warn_kind(operation);  // a 2D block is open: the wrong kind
        return;
    }
    if (!mesh_alive(mesh, expected)) {
        if (!(warned_mask_ & kWarnMeshUnknown)) {
            warned_mask_ |= kWarnMeshUnknown;
            ws::core::warn("ui: {} dropped - mesh handle {} names no live "
                           "mesh of that vertex format (destroyed, stale, "
                           "wrong family, or never created)",
                           operation, mesh.id);
        }
        return;
    }
    if (transform.scale <= 0.0f) {
        if (!(warned_mask_ & kWarnMeshTransform)) {
            warned_mask_ |= kWarnMeshTransform;
            ws::core::warn("ui: {} dropped - transform scale {} is not positive",
                           operation, transform.scale);
        }
        return;
    }
    record_mesh(material, transform, meshes_[mesh.id & kSlotMask]);
}

ws::core::Status Renderer2D::set_light(const r3d::Light3D& light) {
    // Scene state, not a draw: no block gate (the set_layer standing),
    // but the direction must exist - a zero vector is a refuse-and-keep
    // (the previous light stays, the Status names it).
    const float len_sq = light.dir[0] * light.dir[0] +
                         light.dir[1] * light.dir[1] +
                         light.dir[2] * light.dir[2];
    if (len_sq < 1e-12f) {
        return ws::core::fail(
            6004, "ui",
            "r3d::set_light - the direction is a zero vector (there is no "
            "direction to light along)");
    }
    light_ = light;  // normalized at shade time (Phase 2), stored as given
    return {};
}

ws::core::Status Renderer2D::add_point_light(const r3d::PointLight3D& light) {
    // A frame-scoped submission: outside a frame it would be forgotten
    // before anything drew with it, so that is an error, not a silent drop.
    if (!frame_active_) {
        return ws::core::fail(
            6008, "ui",
            "r3d::add_point_light - called outside a frame (point lights "
            "are per-frame: add them from on_update())");
    }
    const auto finite = [](float v) { return std::isfinite(v); };
    const bool ok = light.radius > 0.0f && finite(light.radius) &&
                    finite(light.position[0]) && finite(light.position[1]) &&
                    finite(light.position[2]) && finite(light.color[0]) &&
                    finite(light.color[1]) && finite(light.color[2]);
    if (!ok) {
        return ws::core::fail(
            6007, "ui",
            "r3d::add_point_light - the radius must be positive and every "
            "number finite");
    }
    if (point_lights_.size() >= static_cast<std::size_t>(r3d::kMaxPointLights)) {
        return ws::core::fail(
            6006, "ui",
            "r3d::add_point_light - the frame already carries the maximum "
            "number of point lights (r3d::kMaxPointLights)");
    }
    point_lights_.push_back(light);
    return {};
}

void Renderer2D::draw_line(float x0, float y0, float x1, float y1,
                           float thickness, std::uint32_t color) {
    if (!accept("draw_line")) {
        return;
    }
    float pos[4][3];
    float uv[4][2];
    if (!batch::line_quad(x0, y0, x1, y1, thickness, pos, uv)) {
        return;  // degenerate: live app data, not worth a warning
    }
    record("draw_line", pos, uv, color, Texture{});  // lines are solid color
}

void Renderer2D::draw_vertex_quad(const float (&pos)[4][2],
                                  const float (&uv)[4][2],
                                  const float (&rgba)[4][4], Texture texture) {
    if (!accept("draw_vertex_quad")) {
        return;
    }
    if (!camera_stashed_) {
        warn_drop("draw_vertex_quad");  // outside any begin()/end() block
        return;
    }
    if (current_perspective_) {
        warn_kind("draw_vertex_quad");  // a 3D block is open: 2D-only form
        return;
    }
    // Straight into the per-corner record path; z is written 0 (every 2D
    // draw sits on the world's z=0 plane, quad_corners' rule).
    float pos3[4][3];
    for (int i = 0; i < 4; ++i) {
        pos3[i][0] = pos[i][0];
        pos3[i][1] = pos[i][1];
        pos3[i][2] = 0.0f;
    }
    record_vcol("draw_vertex_quad", pos3, uv, rgba, texture);
}

void Renderer2D::draw_line(float x0, float y0, float z0, float x1, float y1,
                           float z1, float thickness, std::uint32_t color) {
    if (!accept("draw_line")) {
        return;
    }
    if (!camera_stashed_) {
        warn_drop("draw_line");  // outside any begin()/end() block
        return;
    }
    if (!current_perspective_) {
        warn_kind("draw_line");  // a 2D block is open: the wrong kind
        return;
    }
    float pos[4][3];
    float uv[4][2];
    if (!batch::line_quad3d(x0, y0, z0, x1, y1, z1, thickness,
                            batch::camera_basis(current_camera3d_), pos,
                            uv)) {
        return;  // degenerate: live app data, not worth a warning
    }
    record("draw_line", pos, uv, color, Texture{});  // lines are solid color
}

void Renderer2D::draw_rounded_quad(float x, float y, float w, float h,
                                   float radius, std::uint32_t color,
                                   float rotation) {
    if (!accept("draw_rounded_quad")) {
        return;
    }
    if (w <= 0.0f || h <= 0.0f) {
        return;  // degenerate: live app data, not worth a warning
    }
    // Corners cannot overlap: the radius caps at half the shorter side.
    radius = std::min(radius, std::min(w, h) * 0.5f);
    if (radius <= 0.5f) {
        // A sub-pixel radius is an honest square quad - an
        // antialiasing ramp narrower than a pixel buys nothing.
        float pos[4][3];
        batch::quad_corners(x, y, w, h, rotation, pos);
        record("draw_rounded_quad", pos, kQuadUV, color, Texture{});
        return;
    }
    // One quad, shaded by an SDF: uv are the rect's normalized local
    // coordinates (they ride the TL/TR/BR/BL corners, so rotation keeps
    // them rigid), and the radius rides the command for the replay's
    // push_rounded_quad route - the batch packs it into a NEGATIVE
    // tex_index, the never-a-texture discriminator shaders/batch.frag
    // branches on to reconstruct the rounded-box coverage analytically.
    // No mask texture, no nine slices, no upload-failure degradation:
    // headless tests record the same geometry the GPU shades.
    float pos[4][3];
    batch::quad_corners(x, y, w, h, rotation, pos);
    record("draw_rounded_quad", pos, kQuadUV, color, Texture{}, radius);
}

void Renderer2D::draw_rounded_outline(float x, float y, float w, float h,
                                      float radius, float thickness,
                                      std::uint32_t color,
                                      std::uint32_t face) {
    // Degenerate gates first: a non-positive stroke or an empty rect is
    // nothing (live app data, not worth a warning - the draw contract).
    if (thickness <= 0.0f || w <= 0.0f || h <= 0.0f) {
        return;
    }
    // The outer rounded quad - the ring's outer edge.
    draw_rounded_quad(x, y, w, h, radius, color);
    // The inner face quad, inset by the stroke: the caller's surface,
    // repainted over the outer quad's middle. When the stroke eats the
    // whole rect the inner is nothing - the ring IS the face, honestly
    // drawn as the outer quad alone.
    const float iw = w - 2.0f * thickness;
    const float ih = h - 2.0f * thickness;
    if (iw > 0.0f && ih > 0.0f) {
        draw_rounded_quad(x + thickness, y + thickness, iw, ih,
                          std::max(0.0f, radius - thickness), face);
    }
}

void Renderer2D::draw_shadow(float x, float y, float w, float h, float radius,
                             float blur, std::uint32_t color) {
    // A non-positive blur, an empty rect or a transparent shadow draws
    // nothing - the theme-gated contract (blur 0 is the stock's "no
    // shadow").
    if (blur <= 0.0f || w <= 0.0f || h <= 0.0f || (color & 0xFFu) == 0u) {
        return;
    }
    // The documented 4-layer stack, OUTERMOST first (painter's order: the
    // faint wide layers sit under, the tight strong one paints last on
    // top near the surface). Layer i: outset = blur * step (1.0 down to
    // 0.25), alpha the color's own times the matching weight (0.15 up to
    // 0.45) - the center accumulates the stack, the outer fringe sees
    // only the last faint layer, and the falloff reads soft. The steps
    // were picked by eye against the stock popup face on both chromes
    // and written down here so the look is a spec, not a mood.
    constexpr float kOutset[4] = {1.0f, 0.75f, 0.50f, 0.25f};
    constexpr float kAlpha[4] = {0.15f, 0.20f, 0.30f, 0.45f};
    const float base_alpha = static_cast<float>(color & 0xFFu);
    for (int i = 0; i < 4; ++i) {
        const float o = blur * kOutset[i];
        const float a = base_alpha * kAlpha[i];
        const std::uint32_t layer = (color & 0xFFFFFF00u) |
                                    static_cast<std::uint32_t>(a + 0.5f);
        draw_rounded_quad(x - o, y - o, w + 2.0f * o, h + 2.0f * o,
                          radius + o, layer);
    }
}

FrameSize Renderer2D::frame_size() const {
    return FrameSize{fb_width_, fb_height_};
}

Texture Renderer2D::load_texture(const char* path) {
    Texture texture{};
    if (device_ == VK_NULL_HANDLE) {
        // No GPU context (headless tests, or a call before init()) - white,
        // not a crash.
        ws::core::warn("ui: r2d::load_texture('{}') fell back to white - no "
                       "GPU context is alive", path);
        return texture;
    }
    if (path == nullptr || *path == '\0') {
        ws::core::warn("ui: r2d::load_texture() received an empty path "
                       "(using white)");
        return texture;
    }
    // Force 4 B/px for the R8G8B8A8_UNORM texture registry.
    auto decoded = ws::image::load_file(
        path, ws::image::LoadOptions{ws::image::Channels::rgba});
    if (!decoded) {
        ws::core::warn("ui: r2d::load_texture('{}') failed - {} (using white)",
                       path, decoded.error().message);
        return texture;
    }
    if (!upload_texture(decoded->pixels.data(), decoded->width,
                       decoded->height, &texture)) {
        ws::core::warn("ui: r2d::load_texture('{}') upload failed - using "
                       "white", path);
        texture = Texture{};
    }
    return texture;
}

Texture Renderer2D::load_texture_from_memory(const void* data,
                                             std::size_t size) {
    Texture texture{};
    if (device_ == VK_NULL_HANDLE) {
        // No GPU context (headless tests, or a call before init()) -
        // the load_texture contract: white, not a crash.
        ws::core::warn("ui: r2d::load_texture_from_memory() fell back to "
                       "white - no GPU context is alive");
        return texture;
    }
    if (data == nullptr || size == 0 ||
        size > static_cast<std::size_t>(INT_MAX)) {
        // stb's length parameter is an int; anything past INT_MAX would
        // wrap it, not size it.
        ws::core::warn("ui: r2d::load_texture_from_memory() failed - {} "
                       "bytes is not decodable image data (using white)",
                       size);
        return texture;
    }
    // Force 4 B/px for the R8G8B8A8_UNORM texture registry.
    const auto* encoded = static_cast<const std::uint8_t*>(data);
    auto decoded = ws::image::load_memory(
        std::span<const std::uint8_t>(encoded, size),
        ws::image::LoadOptions{ws::image::Channels::rgba});
    if (!decoded) {
        ws::core::warn("ui: r2d::load_texture_from_memory() failed - {} "
                       "(using white)",
                       decoded.error().message);
        return texture;
    }
    if (!upload_texture(decoded->pixels.data(), decoded->width,
                        decoded->height, &texture)) {
        ws::core::warn("ui: r2d::load_texture_from_memory() upload failed "
                       "- using white");
        texture = Texture{};
    }
    return texture;
}

void Renderer2D::destroy_texture(Texture texture) {
    if (device_ == VK_NULL_HANDLE) {
        // No GPU context: nothing was ever uploaded through this handle -
        // the loaders' warn-and-degrade contract.
        ws::core::warn("ui: r2d::destroy_texture({}) dropped - no GPU "
                       "context is alive",
                       texture.id);
        return;
    }
    if (texture.id == 0) {
        ws::core::warn("ui: r2d::destroy_texture(0) refused - the white "
                       "fallback is never destroyed");
        return;
    }
    const std::uint32_t slot = texture.id & kSlotMask;
    const std::uint32_t gen = (texture.id >> kGenShift) & kGenMask;
    if (slot >= textures_.size() || textures_[slot].generation != gen) {
        // Unknown, already destroyed, or its slot reused by a later load:
        // a warned no-op either way. Cold (load-granularity) path, so the
        // warn needs no once-per-frame guard.
        ws::core::warn("ui: r2d::destroy_texture({}) dropped - unknown or "
                       "already destroyed texture id",
                       texture.id);
        return;
    }
    // The generation bump is what kills the handle: record() fails every
    // later draw with it, so the frame this call runs in is the LAST
    // that can hold the image. frame_index_ is the SUBMISSION clock
    // (flush() bumps it; a frame that drops never submits and never
    // counts), so at this moment the recording frame - if it renders -
    // is submit number frame_index_ + 1: the stamp buys TWO more submits
    // of slack, and the flush that reaches it has, at entry, already
    // waited the fence the submit kMaxFramesInFlight back signaled (and
    // by the acquire chain, every older one) - which covers this frame
    // and everything before it. A dropped frame recorded nothing the
    // batch replayed, so its absence only delays the free, never
    // unsafens it.
    textures_[slot].generation =
        (textures_[slot].generation + 1) & kGenMask;
    retire_queue_.push_back(
        RetireEntry{slot, frame_index_ + kMaxFramesInFlight + 1});
}

void Renderer2D::register_atlas_page(Texture page,
                                     std::vector<atlas::Rect> rects) {
    if (page.id == kNoAtlasPage) {
        // The sentinel itself can never be a map key (id + 1 would wrap).
        // Unreachable from production - ids are registry indexes, and the
        // bindless tier caps them far below the sentinel - so this is
        // garbage armor, not a path any real caller can take.
        ws::core::warn("ui: r2d::register_atlas_page refused texture id {} "
                       "- its sprites render white",
                       page.id);
        return;
    }
    const std::uint32_t index =
        static_cast<std::uint32_t>(atlas_pages_.size());
    atlas_pages_.push_back(AtlasPage{page, std::move(rects)});
    // The dense map is keyed by the page's SLOT, so a freed slot a later
    // page reuses rebinds to the new tenant; the stored page keeps the
    // FULL id, and that is what find_sprite_rect compares, so a stale
    // handle never resolves to the slot's new page. Fresh entries are
    // the sentinel (not a page); synthetic test ids land here
    // untouched, registry or not.
    const std::uint32_t slot = page.id & kSlotMask;
    if (page_of_texture_.size() <= slot) {
        page_of_texture_.resize(slot + 1, kNoAtlasPage);
    }
    page_of_texture_[slot] = index;
}

Texture Renderer2D::upload_atlas_page(const void* pixels, std::uint32_t size,
                                      std::vector<atlas::Rect> rects) {
    // Headless/pre-init or a failed staging: Texture{} (id 0), and the
    // caller's degraded path takes over - load_atlas hands white sprites,
    // the lazy bake keeps page-0 glyph quads that drop but still advance.
    if (device_ == VK_NULL_HANDLE) {
        return Texture{};
    }
    Texture texture{};
    if (!upload_texture(pixels, size, size, &texture)) {
        return Texture{};
    }
    register_atlas_page(texture, std::move(rects));
    return texture;
}

const atlas::Rect* Renderer2D::find_sprite_rect(const Sprite& sprite) const {
    // O(1): the dense map carries SLOT -> atlas_pages_ index. This runs
    // once per sprite and once per glyph in draw_text, so it must not
    // scale with the page count. Slots past the map = never registered
    // as a page.
    const std::uint32_t slot = sprite.page & kSlotMask;
    if (slot >= page_of_texture_.size()) {
        return nullptr;  // not a registered atlas page
    }
    const std::uint32_t index = page_of_texture_[slot];
    if (index == kNoAtlasPage) {
        return nullptr;  // not a page - or a page whose slot was freed
    }
    const AtlasPage& page = atlas_pages_[index];
    // Full-id equality: a destroyed page, or a stale handle whose slot a
    // later page reused, must not resolve to whatever the slot holds now.
    if (page.texture.id != sprite.page) {
        return nullptr;  // the handle predates the page at this slot
    }
    if (sprite.index >= page.rects.size()) {
        return nullptr;  // the right page, but no such sprite
    }
    return &page.rects[sprite.index];
}

void Renderer2D::draw_sprite(float x, float y, float w, float h,
                             std::uint32_t color, Sprite sprite,
                             float rotation) {
    if (!accept("draw_sprite")) {
        return;
    }
    float pos[4][3];
    batch::quad_corners(x, y, w, h, rotation, pos);
    // Page 0 is the white sentinel (failed loads degrade to it) - it draws
    // silently. Any other unresolvable sprite is an app bug worth one warn.
    const atlas::Rect* rect =
        sprite.page == 0 ? nullptr : find_sprite_rect(sprite);
    if (rect != nullptr) {
        const float uv[4][2] = {
            {rect->u0, rect->v0},  // TL
            {rect->u1, rect->v0},  // TR
            {rect->u1, rect->v1},  // BR
            {rect->u0, rect->v1},  // BL
        };
        record("draw_sprite", pos, uv, color, Texture{sprite.page});
    } else {
        if (sprite.page != 0) {
            warn_sprite(sprite);
        }
        record("draw_sprite", pos, kQuadUV, color, Texture{});
    }
}

void Renderer2D::draw_sprite(float x, float y, float z, float w, float h,
                             std::uint32_t color, Sprite sprite) {
    if (!accept("draw_sprite")) {
        return;
    }
    if (!camera_stashed_) {
        warn_drop("draw_sprite");  // outside any begin()/end() block
        return;
    }
    if (!current_perspective_) {
        warn_kind("draw_sprite");  // a 2D block is open: the wrong kind
        return;
    }
    float pos[4][3];
    batch::billboard_corners(x, y, z, w, h,
                             batch::camera_basis(current_camera3d_), pos);
    // Rect resolution is the 2D body's, verbatim - only the corners differ
    // (billboard, center-anchored). Page 0 is the white sentinel (failed
    // loads degrade to it) - it draws silently. Any other unresolvable
    // sprite is an app bug worth one warn.
    const atlas::Rect* rect =
        sprite.page == 0 ? nullptr : find_sprite_rect(sprite);
    if (rect != nullptr) {
        const float uv[4][2] = {
            {rect->u0, rect->v0},  // TL
            {rect->u1, rect->v0},  // TR
            {rect->u1, rect->v1},  // BR
            {rect->u0, rect->v1},  // BL
        };
        record("draw_sprite", pos, uv, color, Texture{sprite.page});
    } else {
        if (sprite.page != 0) {
            warn_sprite(sprite);
        }
        record("draw_sprite", pos, kQuadUV, color, Texture{});
    }
}

void Renderer2D::draw_sprite_quad(const Sprite& sprite,
                                  const float (&pos)[4][3],
                                  const float (&uv)[4][2],
                                  std::uint32_t color, bool text_sdf) {
    if (!camera_stashed_) {
        warn_drop("draw_sprite_quad");  // outside any begin()/end() block
        return;
    }
    // Record as a glyph quad: the sprite's page supplies the texture,
    // and the glyph channel tags it for the shader - text=true routes
    // the coverage path (alpha-channel mask + the contrast curve), the
    // text_sdf spelling routes the distance-field path (the analytic
    // ramp + the same curve). Glyph pages are white-RGB with the mask
    // or the field in alpha, so this is ONLY for glyph-page sprites; a
    // plain draw_sprite/draw_image quad must never come through here.
    record("draw_sprite_quad", pos, uv, color, Texture{sprite.page}, 0.0f,
           !text_sdf, text_sdf);
}

FrameSize Renderer2D::sprite_size(Sprite sprite) const {
    const atlas::Rect* rect =
        sprite.page == 0 ? nullptr : find_sprite_rect(sprite);
    if (rect == nullptr) {
        return FrameSize{};
    }
    return FrameSize{static_cast<float>(rect->w), static_cast<float>(rect->h)};
}

float Renderer2D::draw_text(float x, float y, const char* utf8_text,
                            const Font& font, std::uint32_t color) {
    if (utf8_text == nullptr) {
        return 0.0f;  // measure_text(nullptr) reports the same nothing
    }
    // Text is just more sprites: one quad per visible glyph through the
    // draw_sprite_quad path, so a string carries the caller's layer, clip and
    // camera block, and its glyphs land in one batch run (one page texture
    // = one texture-table slot). (x, y) is the LINE BOX's top-left - the
    // box widgets center on their rows; glyph offsets already reach down
    // to the baseline from there. No early-outs on the font's data: every
    // glyph the font answers advances (visible or not), nothing else does
    // - so the return is structurally measure_text's exact value, whatever
    // the font.
    //
    // Whole-pixel snap: on an axis-aligned, zoom-1 2D camera - the gui's
    // screen mode - each glyph's quad origin rounds onto the pixel grid,
    // so the baked texels land texel-on-pixel and the text reads crisp.
    // The PEN keeps its exact fractional advance; each glyph rounds its
    // own box, so spacing stays the bake's, and one bake's shared
    // fractional ascent (plus integer bitmap boxes) keeps the per-glyph
    // Y rounds mutually aligned. A rotated or zoomed camera, or a 3D
    // block, skips the snap: fractional positions are the truth there,
    // and sub-pixel camera motion must stay smooth. Camera pan is not a
    // gate - a fractional pan shifts every glyph by one common phase;
    // the snap kills per-glyph jitter, not uniform motion.
    // SDF fonts never snap: the field's analytic ramp is the antialiasing
    // (rounding the quad would quantize the ramp's input for nothing),
    // and a canvas label under zoom has no texel-on-pixel grid to land
    // on anyway.
    const font::FontExtra* extra = font.extras_state();
    const bool use_shader_contrast = extra->options.shader_contrast;
    const bool font_is_sdf = extra->options.sdf;
    // The screen-space origin of the world: at zoom 1 / rotation 0 a world
    // point lands on screen at (world - cam + frame/2). The snap must round
    // THAT sum, not the world coordinate: rounding in world space and then
    // letting a fractional camera pan / odd frame size shift the result
    // puts every glyph back at a fractional screen position, and the
    // linear sampler blurs the whole string.
    float snap_off_x = 0.0f;
    float snap_off_y = 0.0f;
    bool snap = false;
    if (!font_is_sdf && camera_stashed_ && !current_perspective_) {
        const Camera2D& cam = frame_cameras_[current_epoch_ - 1].camera;
        snap = cam.rotation == 0.0f && cam.zoom == 1.0f;
        if (snap) {
            snap_off_x = static_cast<float>(fb_width_) * 0.5f - cam.x;
            snap_off_y = static_cast<float>(fb_height_) * 0.5f - cam.y;
        }
    }
    const char* s = utf8_text;
    float pen_x = x;
    for (std::uint32_t cp = font::utf8_next(s); cp != 0u;
         cp = font::utf8_next(s)) {
        const Font::Glyph* g = font.glyph(cp);
        if (g == nullptr) {
            continue;  // the controls (cp < 32): no draw, no advance
        }
        // sprite.page 0 = a page that failed to upload: a white box would
        // read as a glyph-shaped artifact, so the quad drops - the advance
        // stays honest, measure_text never counted the bitmap anyway.
        if (g->width > 0.0f && g->height > 0.0f && g->sprite.page != 0) {
            const float gx = pen_x + g->offset_x;
            const float gy = y + g->offset_y;
            // Resolve the sprite's UV rect from the atlas page.
            const atlas::Rect* rect = find_sprite_rect(g->sprite);
            if (rect != nullptr) {
                const float gx_snapped =
                    snap ? std::roundf(gx + snap_off_x) - snap_off_x : gx;
                const float gy_snapped =
                    snap ? std::roundf(gy + snap_off_y) - snap_off_y : gy;
                float pos[4][3];
                batch::quad_corners(gx_snapped, gy_snapped, g->width, g->height,
                                    0.0f, pos);
                const float uv[4][2] = {
                    {rect->u0, rect->v0},  // TL
                    {rect->u1, rect->v0},  // TR
                    {rect->u1, rect->v1},  // BR
                    {rect->u0, rect->v1},  // BL
                };
                // Icons (Private Use Area U+E000-U+F8FF) are shapes, not letters:
                // they stay on the plain sprite path even in a shader-contrast font.
                const bool is_icon = (cp >= 0xE000 && cp <= 0xF8FF);
                // The glyph channel, per glyph: an SDF font's letters ride the
                // distance-field band (the analytic ramp keeps them sharp at
                // zoom/rotation); a shader-contrast bitmap font's letters ride
                // the coverage band; everything else (icons, baked-contrast
                // bitmaps) is a plain sprite.
                if (font_is_sdf && !is_icon) {
                    draw_sprite_quad(g->sprite, pos, uv, color,
                                     /*text_sdf=*/true);
                } else if (use_shader_contrast && !is_icon) {
                    draw_sprite_quad(g->sprite, pos, uv, color);
                } else {
                    record("draw_text_plain", pos, uv, color, Texture{g->sprite.page},
                           0.0f, false);
                }
            }
        }
        pen_x += g->advance;
    }
    return pen_x - x;
}

std::vector<Sprite> Renderer2D::load_atlas(
    std::initializer_list<const char*> paths) {
    const std::size_t count = paths.size();
    std::vector<Sprite> sprites(count);  // failures keep Sprite{} (white)
    if (device_ == VK_NULL_HANDLE) {
        // Headless or pre-init: the load_texture contract - white, no crash.
        ws::core::warn("ui: r2d::load_atlas() fell back to white sprites - "
                       "no GPU context is alive");
        return sprites;
    }

    // Load everything first (pure CPU), pack (which copies), then the image
    // buffers can go. Each page uploads once, afterwards.
    std::vector<atlas::SourceImage> sources(count);
    std::vector<ws::image::Image> images;  // keep alive until packing done
    images.reserve(count);
    std::size_t i = 0;
    for (const char* path : paths) {
        auto result = ws::image::load_rgba8_file(path);
        if (result) {
            images.push_back(std::move(*result));
            sources[i] = {images.back().pixels.data(),
                          images.back().width, images.back().height};
        } else {
            ws::core::warn("ui: r2d::load_atlas('{}') failed - {} (white "
                           "sprite)",
                           path, result.error().message);
        }
        ++i;
    }
    atlas::Packing packed = atlas::pack(sources.data(), count);
    // images goes out of scope here, freeing the decoded pixels

    // A failed page upload degrades only its sprites, not the whole atlas.
    std::vector<std::uint32_t> page_ids(packed.pages.size(), 0);
    for (std::size_t p = 0; p < packed.pages.size(); ++p) {
        atlas::Page& page = packed.pages[p];
        const Texture texture = upload_atlas_page(
            page.pixels.data(), page.size, std::move(page.rects));
        page_ids[p] = texture.id;
    }
    for (std::size_t s = 0; s < count; ++s) {
        const atlas::Placement& place = packed.assigned[s];
        if (place.page < page_ids.size() && page_ids[place.page] != 0) {
            sprites[s] = Sprite{page_ids[place.page], place.index};
        }
    }
    return sprites;
}

Font Renderer2D::load_font(const char* path, float pixel_height,
                         const FontBakeOptions& options) {
    if (device_ == VK_NULL_HANDLE) {
        // Headless or pre-init: the loaders' contract - warn, degrade to
        // empty (draw_text then draws nothing, measure_text reports 0).
        ws::core::warn("ui: r2d::load_font('{}') fell back to an empty font "
                       "- no GPU context is alive",
                       path != nullptr ? path : "(null)");
        return {};
    }

    // Bake first (pure CPU), then the shared page pipeline.
    const font::BakedFont baked = font::bake_file(path, pixel_height, options);
    if (!baked.ok) {
        ws::core::warn("ui: r2d::load_font('{}') failed - empty font",
                       path != nullptr ? path : "(null)");
        return {};
    }
    return publish_baked_font(baked, options);
}

Font Renderer2D::load_default_font(DefaultFontWeight weight,
                                   float pixel_height,
                                   const FontBakeOptions& options) {
    if (device_ == VK_NULL_HANDLE) {
        ws::core::warn("ui: r2d::load_default_font({}) fell back to an empty "
                       "font - no GPU context is alive",
                       pixel_height);
        return {};
    }
    // The embedded face cannot fail to parse; an invalid size still
    // bakes nothing (bake_inter's own guard), so the warn-and-empty
    // contract covers it the same way load_font's does.
    const std::span<const std::uint8_t> ttf =
        weight == DefaultFontWeight::semibold ? font::inter_semibold_ttf()
                                             : font::inter_regular_ttf();
    const font::BakedFont baked = font::bake_inter(ttf, pixel_height, options);
    if (!baked.ok) {
        ws::core::warn("ui: r2d::load_default_font({}) failed - empty font",
                       pixel_height);
        return {};
    }
    return publish_baked_font(baked, options);
}

Font Renderer2D::load_default_mono_font(float pixel_height,
                                         const FontBakeOptions& options) {
    if (device_ == VK_NULL_HANDLE) {
        ws::core::warn("ui: r2d::load_default_mono_font({}) fell back to an "
                       "empty font - no GPU context is alive",
                       pixel_height);
        return {};
    }
    // The mono face's own bytes through the same bake: the same
    // cannot-fail-to-parse contract, the same invalid-size refusal.
    const font::BakedFont baked =
        font::bake_inter(font::jetbrains_mono_ttf(), pixel_height, options);
    if (!baked.ok) {
        ws::core::warn("ui: r2d::load_default_mono_font({}) failed - empty "
                       "font",
                       pixel_height);
        return {};
    }
    return publish_baked_font(baked, options);
}

Font Renderer2D::publish_baked_font(const font::BakedFont& baked,
                                    const FontBakeOptions& options) {
    // Every glyph's metrics first (advances and offsets need no atlas);
    // sprites patch in after packing. Only glyphs WITH bitmaps feed the
    // packer - the space and other blanks advance but never draw, and a
    // blank cell would only waste page room. The baked fallback box is
    // a glyph like any other here: it rides the pages with the rest.
    std::vector<Font::Glyph> glyphs(baked.glyphs.size());
    std::vector<atlas::SourceImage> sources;
    std::vector<std::size_t> baked_index;  // sources[i] -> baked.glyphs slot
    sources.reserve(baked.glyphs.size() + font::kIconCount);
    for (std::size_t i = 0; i < baked.glyphs.size(); ++i) {
        const font::BakedGlyph& g = baked.glyphs[i];
        Font::Glyph& out = glyphs[i];
        out.advance = g.advance;
        out.offset_x = g.offset_x;
        out.offset_y = g.offset_y;
        out.width = static_cast<float>(g.w);
        out.height = static_cast<float>(g.h);
        if (g.w > 0 && g.h > 0) {
            sources.push_back(atlas::SourceImage{g.rgba.data(), g.w, g.h});
            baked_index.push_back(i);
        }
    }

    // The built-in icons ride the same pack (P6). Their analytic shapes
    // bake above text resolution: the command toolbar draws a 16 px font's
    // icons at 22 px, and the old text-sized source made every edge an
    // upscale. The sprites carry the extra texels; the Glyph metrics below
    // stay logical so draw_text's direct-icon spelling keeps its old box.
    // advance 0 and the sentinel-sprite degrade keep them out of text flow.
    std::vector<Font::Glyph> icon_glyphs(font::kIconCount);
    // The icons' bitmaps must OUTLIVE the pack below: sources borrow
    // rgba.data() raw pointers (the ASCII loop borrows baked.glyphs the
    // same way), so the BakedGlyphs live here for the whole function -
    // a per-iteration local would free its buffer at every loop's end
    // and the packer would blit freed memory into the icon cells.
    std::vector<font::BakedGlyph> icon_bitmaps =
        font::bake_stock_icons(baked.pixel_height);
    const float icon_logical_side = static_cast<float>(
        static_cast<std::uint32_t>(baked.pixel_height) + 2u);
    for (std::uint32_t i = 0; i < font::kIconCount; ++i) {
        const font::BakedGlyph& icon = icon_bitmaps[i];
        if (icon.w == 0 || icon.h == 0) {
            continue;
        }
        Font::Glyph& out = icon_glyphs[i];
        out.advance = 0.0f;
        out.offset_x = 0.0f;
        out.offset_y = 0.0f;
        out.width = icon_logical_side;
        out.height = icon_logical_side;
        sources.push_back(
            atlas::SourceImage{icon.rgba.data(), icon.w, icon.h});
        // sources[i] -> icon_glyphs slot, encoded past the bake's
        // own size and decoded after packing.
        baked_index.push_back(baked.glyphs.size() + i);
    }

    if (!sources.empty()) {
        atlas::Packing packed = atlas::pack(sources.data(), sources.size());
        // A failed page upload degrades only its glyphs, like load_atlas.
        std::vector<std::uint32_t> page_ids(packed.pages.size(), 0);
        for (std::size_t p = 0; p < packed.pages.size(); ++p) {
            atlas::Page& page = packed.pages[p];
            const Texture texture = upload_atlas_page(
                page.pixels.data(), page.size, std::move(page.rects));
            page_ids[p] = texture.id;
        }
        for (std::size_t s = 0; s < baked_index.size(); ++s) {
            const atlas::Placement& place = packed.assigned[s];
            if (place.page >= page_ids.size() || page_ids[place.page] == 0) {
                continue;
            }
            const std::size_t slot = baked_index[s];
            const Sprite sprite{page_ids[place.page], place.index};
            if (slot < baked.glyphs.size()) {
                glyphs[slot].sprite = sprite;
            } else {
                icon_glyphs[slot - baked.glyphs.size()].sprite = sprite;
            }
        }
    }
    Font font(baked.pixel_height, baked.line_height, glyphs.data(),
              static_cast<std::uint32_t>(glyphs.size()));
    // The growing half's baseline comes from the primary bake's own
    // ascent - the number a stacked face's glyphs fold against, so its
    // lazy bakes sit on the same baseline the inline glyphs drew on.
    // The options ride along too: a font baked with a coverage tuning
    // keeps that tuning for every glyph it grows later.
    font.extras_state()->baseline_y = baked.ascent_px;
    font.extras_state()->baseline_known = true;
    font.extras_state()->options = options;
    // The icons, into the lazy table (find_glyph answers them; a font
    // that somehow baked none keeps the sentinel degrade).
    for (std::uint32_t i = 0; i < font::kIconCount; ++i) {
        font.extras_state()->glyphs.emplace(font::kIconFirst + i,
                                            icon_glyphs[i]);
    }
    return font;
}

// --- the tint bracket's stack (the free-function layer's own) ----------
// A tiny color-multiplication stack: push_tint/pop_tint manage it here,
// every colored draw call multiplies through tint_apply() on its way to
// the active renderer, and the frame entries (begin) empty it so a
// stray pop-less scope cannot leak into the next frame. Depth cap 4
// with the usual balanced degrade.
namespace {
constexpr int kMaxTints = 4;
std::uint32_t g_tints[kMaxTints] = {};
int g_tint_depth = 0;
bool g_tint_overflow_warned = false;

// The per-channel multiply, exact at the identity (255 * c / 255 == c).
inline std::uint32_t tint_apply(std::uint32_t color) {
    if (g_tint_depth <= 0) {
        return color;
    }
    const std::uint32_t tint = g_tints[g_tint_depth - 1];
    if (tint == 0xFFFFFFFFu) {
        return color;  // the identity fast path: byte-for-byte unchanged
    }
    const auto channel = [](std::uint32_t a, std::uint32_t b) {
        return (a * b + 127u) / 255u;  // rounded, exact at 0 and 255
    };
    const std::uint32_t r = channel(color >> 24, tint >> 24);
    const std::uint32_t g = channel((color >> 16) & 0xFFu,
                                    (tint >> 16) & 0xFFu);
    const std::uint32_t b = channel((color >> 8) & 0xFFu,
                                    (tint >> 8) & 0xFFu);
    const std::uint32_t a = channel(color & 0xFFu, tint & 0xFFu);
    return (r << 24) | (g << 16) | (b << 8) | a;
}

// The vertex-quad form: four float colors scaled by the tint.
inline void tint_apply_rgba(float (&rgba)[4][4]) {
    if (g_tint_depth <= 0 || g_tints[g_tint_depth - 1] == 0xFFFFFFFFu) {
        return;
    }
    const std::uint32_t tint = g_tints[g_tint_depth - 1];
    for (int v = 0; v < 4; ++v) {
        for (int c = 0; c < 4; ++c) {
            const std::uint32_t scale = (tint >> (24 - 8 * c)) & 0xFFu;
            rgba[v][c] = rgba[v][c] * static_cast<float>(scale) / 255.0f;
        }
    }
}

void tint_stack_reset() {
    g_tint_depth = 0;
}
}  // namespace

// --- public free functions ----------------------------------------------------

namespace {

Renderer2D* g_active = nullptr;

// No app is running at all (or run() has returned): warn once per process -
// this is an app bug, not something to spam per call.
void warn_no_app(const char* what) {
    static bool warned = false;
    if (warned) {
        return;
    }
    warned = true;
    ws::core::warn("ui: r2d::{} dropped - no app is running (the 2D API only "
                   "draws while App::run() is active)", what);
}

}  // namespace

void set_active(Renderer2D* renderer) {
    g_active = renderer;
}

Renderer2D* active_renderer() {
    return g_active;
}

void warn_no_app_r3d(const char* what) {
    warn_no_app(what);  // the same once-per-process warn, shared seam
}

void begin() {
    tint_stack_reset();
    if (g_active != nullptr) {
        g_active->begin_screen();
    } else {
        warn_no_app("begin");
    }
}

void begin(const Camera2D& camera) {
    tint_stack_reset();
    if (g_active != nullptr) {
        g_active->begin(camera);
    } else {
        warn_no_app("begin");
    }
}

void begin(const Camera3D& camera) {
    tint_stack_reset();
    if (g_active != nullptr) {
        g_active->begin(camera);
    } else {
        warn_no_app("begin");
    }
}

void end() {
    if (g_active != nullptr) {
        g_active->end();
    } else {
        warn_no_app("end");
    }
}

void set_layer(std::uint32_t layer) {
    if (g_active != nullptr) {
        g_active->set_layer(layer);
    } else {
        warn_no_app("set_layer");
    }
}

void push_clip(float x, float y, float width, float height) {
    if (g_active != nullptr) {
        g_active->push_clip(x, y, width, height);
    } else {
        warn_no_app("push_clip");
    }
}

void pop_clip() {
    if (g_active != nullptr) {
        g_active->pop_clip();
    } else {
        warn_no_app("pop_clip");
    }
}

void push_clip_escape(float x, float y, float width, float height) {
    if (g_active != nullptr) {
        g_active->push_clip_escape(x, y, width, height);
    } else {
        warn_no_app("push_clip_escape");
    }
}

void push_tint(std::uint32_t tint) {
    if (g_tint_depth >= kMaxTints) {
        if (!g_tint_overflow_warned) {
            g_tint_overflow_warned = true;
            ws::core::warn("ui: r2d tint stack clamped at {} - a deeper "
                           "bracket tints nothing",
                           kMaxTints);
        }
        return;
    }
    g_tints[g_tint_depth++] = tint;
}

void pop_tint() {
    if (g_tint_depth > 0) {
        --g_tint_depth;
    }
}

void draw_quad(float x, float y, float w, float h, std::uint32_t color,
               Texture texture, float rotation) {
    if (g_active != nullptr) {
        g_active->draw_quad(x, y, w, h, tint_apply(color), texture,
                            rotation);
    } else {
        warn_no_app("draw_quad");
    }
}

void draw_quad(float x, float y, float z, float w, float h,
               std::uint32_t color, Texture texture) {
    if (g_active != nullptr) {
        g_active->draw_quad(x, y, z, w, h, tint_apply(color), texture);
    } else {
        warn_no_app("draw_quad");
    }
}

void draw_line(float x0, float y0, float x1, float y1, float thickness,
               std::uint32_t color) {
    if (g_active != nullptr) {
        g_active->draw_line(x0, y0, x1, y1, thickness, tint_apply(color));
    } else {
        warn_no_app("draw_line");
    }
}

// MSVC-friendly array reference via typedefs (matches header).
using VertexQuadPositions = const float[4][2];
using VertexQuadTexCoords = const float[4][2];
using VertexQuadColors = const float[4][4];

void draw_vertex_quad(VertexQuadPositions& pos, VertexQuadTexCoords& uv,
                      VertexQuadColors& rgba, Texture texture) {
    if (g_active != nullptr) {
        float tinted[4][4];
        for (int v = 0; v < 4; ++v) {
            for (int c = 0; c < 4; ++c) {
                tinted[v][c] = rgba[v][c];
            }
        }
        tint_apply_rgba(tinted);
        g_active->draw_vertex_quad(pos, uv, tinted, texture);
    } else {
        warn_no_app("draw_vertex_quad");
    }
}

void draw_line(float x0, float y0, float z0, float x1, float y1, float z1,
               float thickness, std::uint32_t color) {
    if (g_active != nullptr) {
        g_active->draw_line(x0, y0, z0, x1, y1, z1, thickness,
                            tint_apply(color));
    } else {
        warn_no_app("draw_line");
    }
}

void draw_rounded_quad(float x, float y, float w, float h, float radius,
                       std::uint32_t color, float rotation) {
    if (g_active != nullptr) {
        g_active->draw_rounded_quad(x, y, w, h, radius, tint_apply(color),
                                    rotation);
    } else {
        warn_no_app("draw_rounded_quad");
    }
}

void draw_rounded_outline(float x, float y, float w, float h, float radius,
                          float thickness, std::uint32_t color,
                          std::uint32_t face) {
    if (g_active != nullptr) {
        g_active->draw_rounded_outline(x, y, w, h, radius, thickness,
                                       tint_apply(color), tint_apply(face));
    } else {
        warn_no_app("draw_rounded_outline");
    }
}

void draw_shadow(float x, float y, float w, float h, float radius, float blur,
                 std::uint32_t color) {
    if (g_active != nullptr) {
        g_active->draw_shadow(x, y, w, h, radius, blur, tint_apply(color));
    } else {
        warn_no_app("draw_shadow");
    }
}

FrameSize frame_size() {
    if (g_active != nullptr) {
        return g_active->frame_size();
    }
    return FrameSize{};
}

Texture load_texture(const char* path) {
    if (g_active != nullptr) {
        return g_active->load_texture(path);
    }
    warn_no_app("load_texture");
    return Texture{};
}

Texture load_texture_from_memory(const void* data, std::size_t size) {
    if (g_active != nullptr) {
        return g_active->load_texture_from_memory(data, size);
    }
    warn_no_app("load_texture_from_memory");
    return Texture{};
}

void destroy_texture(Texture texture) {
    if (g_active != nullptr) {
        g_active->destroy_texture(texture);
    } else {
        warn_no_app("destroy_texture");
    }
}

std::vector<Sprite> load_atlas(std::initializer_list<const char*> paths) {
    if (g_active != nullptr) {
        return g_active->load_atlas(paths);
    }
    warn_no_app("load_atlas");
    return {};
}

void draw_sprite(float x, float y, float w, float h, std::uint32_t color,
                 Sprite sprite, float rotation) {
    if (g_active != nullptr) {
        g_active->draw_sprite(x, y, w, h, tint_apply(color), sprite,
                              rotation);
    } else {
        warn_no_app("draw_sprite");
    }
}

void draw_sprite(float x, float y, float z, float w, float h,
                 std::uint32_t color, Sprite sprite) {
    if (g_active != nullptr) {
        g_active->draw_sprite(x, y, z, w, h, tint_apply(color), sprite);
    } else {
        warn_no_app("draw_sprite");
    }
}

FrameSize sprite_size(Sprite sprite) {
    if (g_active != nullptr) {
        return g_active->sprite_size(sprite);
    }
    return FrameSize{};
}

Font load_font(const char* path, float pixel_height,
               const FontBakeOptions& options) {
    if (g_active != nullptr) {
        return g_active->load_font(path, pixel_height, options);
    }
    warn_no_app("load_font");
    return {};
}

Font load_default_font(float pixel_height, const FontBakeOptions& options) {
    return load_default_font(DefaultFontWeight::regular, pixel_height,
                             options);
}

Font load_default_font(DefaultFontWeight weight, float pixel_height,
                       const FontBakeOptions& options) {
    if (g_active != nullptr) {
        return g_active->load_default_font(weight, pixel_height, options);
    }
    warn_no_app("load_default_font");
    return {};
}

Font load_default_mono_font(float pixel_height,
                            const FontBakeOptions& options) {
    if (g_active != nullptr) {
        return g_active->load_default_mono_font(pixel_height, options);
    }
    warn_no_app("load_default_mono_font");
    return {};
}

std::uint32_t font_bake_pending(Font& font, std::uint32_t batch_cap) {
    // Deliberately NOT the warn_no_app shape: baking fills the font, and
    // the metrics half is real work without a renderer (tests, and any
    // pre-first-frame call) - only the page upload waits for one, by
    // leaving the sprites at page 0 (draw_text drops the quad, the
    // advance stays honest). The public header spells this contract.
    font::FontExtra* extra = font.extras_state();
    if (extra->pending.empty() || batch_cap == 0u) {
        return 0u;
    }
    const std::size_t take =
        std::min<std::size_t>(batch_cap, extra->pending.size());

    // Bake the batch (pure CPU), keeping only meaningful glyphs: one with
    // a bitmap or a real advance. Anything else - a face that stopped
    // carrying its pending codepoint, a degenerate raster - leaves the
    // queue without an entry, and the fallback box keeps answering it.
    std::vector<std::uint32_t> cps;
    std::vector<font::BakedGlyph> baked;
    cps.reserve(take);
    baked.reserve(take);
    for (std::size_t i = 0; i < take; ++i) {
        const std::uint32_t cp = extra->pending[i];
        const font::FaceBake* face = extra->resolve(cp);
        if (face == nullptr) {
            continue;
        }
        font::BakedGlyph g = font::bake_face_glyph(*face, cp,
                                                    extra->baseline_y,
                                                    extra->options);
        if (g.w > 0u || g.advance > 0.0f) {
            cps.push_back(cp);
            baked.push_back(std::move(g));
        }
    }
    // The whole consumed prefix leaves the queue, baked or dropped.
    for (std::size_t i = 0; i < take; ++i) {
        extra->pending_set.erase(extra->pending[i]);
    }
    extra->pending.erase(
        extra->pending.begin(),
        extra->pending.begin() + static_cast<std::ptrdiff_t>(take));
    if (cps.empty()) {
        return 0u;
    }

    // Metrics first, sprites patch in after packing - load_font's shape.
    // Only glyphs WITH bitmaps feed the packer; blanks (the space-likes)
    // advance without pages.
    std::vector<Font::Glyph> glyphs(cps.size());
    std::vector<atlas::SourceImage> sources;
    std::vector<std::size_t> baked_index;  // sources[i] -> cps/baked slot
    sources.reserve(cps.size());
    for (std::size_t i = 0; i < baked.size(); ++i) {
        const font::BakedGlyph& g = baked[i];
        Font::Glyph& out = glyphs[i];
        out.advance = g.advance;
        out.offset_x = g.offset_x;
        out.offset_y = g.offset_y;
        out.width = static_cast<float>(g.w);
        out.height = static_cast<float>(g.h);
        if (g.w > 0u && g.h > 0u) {
            sources.push_back(atlas::SourceImage{g.rgba.data(), g.w, g.h});
            baked_index.push_back(i);
        }
    }

    if (g_active != nullptr && !sources.empty()) {
        // One pack for the whole batch, fresh pages per pack - atlas::pack
        // is one-shot, so each batch grows the font by its own page set.
        // The page is sized to the BATCH (suggest_page_size), not the
        // packer default: lazy bakes run a handful of glyphs per frame,
        // and a fixed 2048px sheet per batch would cost 16 MB of GPU
        // memory apiece. Headless skips the pack entirely: sprites were
        // only ever the upload's business, and the metrics are already
        // in place.
        const std::uint32_t page_size =
            atlas::suggest_page_size(sources.data(), sources.size());
        atlas::Packing packed =
            atlas::pack(sources.data(), sources.size(), page_size);
        std::vector<std::uint32_t> page_ids(packed.pages.size(), 0u);
        for (std::size_t p = 0; p < packed.pages.size(); ++p) {
            atlas::Page& page = packed.pages[p];
            const Texture texture = g_active->upload_atlas_page(
                page.pixels.data(), page.size, std::move(page.rects));
            page_ids[p] = texture.id;
        }
        for (std::size_t s = 0; s < baked_index.size(); ++s) {
            const atlas::Placement& place = packed.assigned[s];
            if (place.page < page_ids.size() && page_ids[place.page] != 0u) {
                glyphs[baked_index[s]].sprite =
                    Sprite{page_ids[place.page], place.index};
            }
        }
    }
    for (std::size_t i = 0; i < cps.size(); ++i) {
        extra->glyphs.insert_or_assign(cps[i], glyphs[i]);
    }
    return static_cast<std::uint32_t>(cps.size());
}

float draw_text(float x, float y, const char* utf8_text, const Font& font,
                std::uint32_t color) {
    if (g_active != nullptr) {
        return g_active->draw_text(x, y, utf8_text, font,
                                   tint_apply(color));
    }
    // No app: the draw drops (warned once, like every call here), but the
    // width is still the honest measure - layout code keeps working.
    warn_no_app("draw_text");
    return font.measure_text(utf8_text);
}

Stats stats() {
    if (g_active != nullptr) {
        return g_active->stats();
    }
    // No warn - the frame_size()/sprite_size() contract: a query with no
    // app running is a zero answer, not an app bug.
    return Stats{};
}

}  // namespace ws::ui::r2d
