#pragma once

// ws::ui::r3d - the mesh-based 3D draw path.
//
// A THIRD pipeline beside r2d's two: the depth-off 2D painter and the
// depth-on billboard/ribbon one (both replay through batch.vert/frag).
// The mesh path draws INDEXED triangles with per-vertex normals - a
// lit, transformable surface family the quad uber-shader cannot spell.
// The 2D uber-shader (batch.vert/.frag) and batch_core's 40-byte
// Vertex are deliberately untouched; the mesh pipeline gets its own
// vertex layout (Vertex3D below) and its own pipeline object
// (shaders/mesh.vert + mesh.frag) in renderer2d_device.cpp.
//
// What it is:
//   - the mesh registry (create/destroy, generation-counted handles),
//     each mesh also living on the GPU as one host-visible buffer
//   - four generators (cube, uv-sphere, plane, cylinder)
//   - command recording against the frame's Camera3D epoch
//   - lighting: one persistent directional light + an ambient floor
//     (set_light), up to kMaxPointLights frame-scoped point lights
//     (add_point_light), a per-material Blinn-Phong highlight
//     (MeshMaterial::specular / shininess), and optional shadows from the
//     directional light (Light3D::cast_shadows; per-draw casts_shadow /
//     receives_shadow). Lit factor: ambient + (1 - ambient) * (the sum of
//     the lights' Lambert terms), with each highlight added on top of the
//     albedo in the light's own color.
//   - the flush: mesh draws are WOVEN between the quad chunks in one
//     stable (layer, camera-epoch) painter's order, so a billboard can
//     sit in front of or behind a mesh. Depth-tested (LEQUAL), back-face
//     culled and src-alpha blended. MeshMaterial::depth_write defaults
//     true; alpha-textured surfaces may disable depth writes, but must
//     be submitted after opaque geometry. This is sorted blending, not
//     order-independent transparency, so overlapping translucent meshes
//     can still show painter's-order artifacts.
//   - on a tie (same layer AND same begin() block) meshes draw BEFORE
//     the block's billboards, so blended quads composite over opaque
//     geometry.
// A device that cannot build the mesh pipeline (logged once at init)
// keeps rendering 2D and skips mesh draws.
//
// Purity: this header is the workspace rule in miniature - a consumer
// compiles it with nothing but ws::core installed. Mesh handles mirror
// Texture handles (see renderer2d.hpp): id 0 is the "nothing" sentinel,
// every other id packs (generation << 20) | slot, and a stale handle
// fails the generation check at record time (warned once per frame,
// nothing recorded).

#include <cstddef>
#include <cstdint>
#include <vector>

#include <ws/core/result.hpp>  // Result/Status: the error currency of the
                               // workspace (root CLAUDE.md, "Error handling")
#include <ws/ui/renderer2d.hpp>  // Texture (mesh materials sample it),
                                 // Camera3D (the block kind draw_mesh
                                 // requires), rgba()

namespace ws::ui::r3d {

// --- handles -----------------------------------------------------------------------

// Opaque mesh handle, the Texture contract verbatim: id 0 = nothing
// (a destroyed or never-created mesh), every other id is
// (generation << 20) | slot. destroy_mesh kills it the moment it
// returns - further draws warn once per frame and record nothing -
// and the freed slot is what a later create reuses, so a stale handle
// kept past that fails the generation check. The 12-bit generation
// wraps after 4096 reuses of one slot (the documented Texture limit's
// own limit - one mesh slot wraps as rarely as a texture slot does).
struct Mesh {
    std::uint32_t id = 0;
};

// The packed-voxel family's typed handle. It shares Mesh's generation and
// retirement rules, but is deliberately not convertible to Mesh: packed bytes
// must never reach the generic float-vertex pipeline.
struct VoxelMesh {
    std::uint32_t id = 0;
};

// --- mesh data ---------------------------------------------------------------------

// One vertex of the mesh layout. pos/normal in the mesh's OWN local
// space (the transform carries it to world; the lighting math in the
// mesh shader rotates the normal by the same transform's
// rotation part). uv over [0,1]². 32 bytes, packed, no padding - the
// mesh pipeline's vertex input state pins these offsets.
struct Vertex3D {
    float pos[3] = {0.0f, 0.0f, 0.0f};
    float normal[3] = {0.0f, 0.0f, 1.0f};
    float uv[2] = {0.0f, 0.0f};
};
static_assert(sizeof(Vertex3D) == 32, "mesh vertex layout is load-bearing (the mesh pipeline's input state)");

// A whole mesh's CPU payload: the generators' answer, create_mesh's
// input. indices name vertices by array position (triangle list,
// three per triangle). An empty mesh is a valid no-op draw (nothing
// records); an out-of-range index fails create_mesh with
// MeshError::bad_index (corrupt data, not a draw-time concern - the
// registry never accepts it, so the GPU never sees it).
struct MeshData {
    std::vector<Vertex3D> vertices;
    std::vector<std::uint32_t> indices;  // triangle list, 3k entries
};

// The six axis-aligned normals available to a packed voxel face. These are
// RENDER-space directions; an application using another coordinate system
// performs its conversion before creating the mesh.
enum class VoxelFace : std::uint8_t {
    positive_x = 0,
    negative_x = 1,
    positive_y = 2,
    negative_y = 3,
    positive_z = 4,
    negative_z = 5,
};

// Twelve bytes, exactly: three u16 chunk-local integer positions, two u8
// integer texture-repeat coordinates, then tile/face/AO/light bytes. The first
// eight bytes are one R16G16B16A16_UINT shader attribute (position.xyz and the
// UV bytes packed into w); the last four are one R8G8B8A8_UINT attribute.
// Positions are restored to
// world space by the draw's Transform3D. UVs are not restricted to [0,1]: the
// fragment stage preserves greedy-quad repetition. AO 0..3 is darkest to
// unoccluded; the packed fragment stage attenuates albedo lighting by
// 0.45 + 0.55 * AO/3, leaving AO3 unchanged. Light is reserved for the later
// propagated-light work and is not shaded yet.
struct VoxelVertex {
    std::uint16_t pos[3] = {0, 0, 0};
    std::uint8_t uv[2] = {0, 0};
    std::uint8_t tile = 0;
    VoxelFace face = VoxelFace::positive_y;
    std::uint8_t ao = 3;
    std::uint8_t light = 0;
};
static_assert(sizeof(VoxelVertex) == 12,
              "voxel vertex layout is load-bearing (the voxel pipeline)");
static_assert(offsetof(VoxelVertex, pos) == 0);
static_assert(offsetof(VoxelVertex, uv) == 6);
static_assert(offsetof(VoxelVertex, tile) == 8);
static_assert(offsetof(VoxelVertex, face) == 9);
static_assert(offsetof(VoxelVertex, ao) == 10);
static_assert(offsetof(VoxelVertex, light) == 11);

// The packed mesh's CPU payload. Index and trailing-partial-triangle rules are
// identical to MeshData; face values outside 0..5 and AO values above 3 are
// rejected before any registry or GPU state changes.
struct VoxelMeshData {
    std::vector<VoxelVertex> vertices;
    std::vector<std::uint32_t> indices;  // triangle list, 3k entries
};

// Optional layout for a packed voxel draw's combined tile sheet. Zeroed
// metadata preserves the original standalone-texture behavior. Otherwise each
// VoxelVertex::tile selects a cell in row-major order; tile_pixels and gutter
// are texels at mip zero. With zero columns/tile_pixels, both mesh families
// use standalone addressing; a nonzero gutter then applies the same LOD cap.
struct VoxelAtlasLayout {
    std::uint8_t columns = 0;
    std::uint8_t tile_pixels = 0;
    std::uint8_t gutter = 0;
};

// The material a mesh draw carries. tint is 0xRRGGBBAA (rgba()'s
// packing, the r2d convention); texture {} (id 0) means untextured -
// the draw shades the tint alone (the pipeline's white-texture
// fallback, the same contract every untextured r2d draw keeps).
struct MeshMaterial {
    std::uint32_t tint = r2d::rgba(255, 255, 255);
    r2d::Texture texture{};
    // The Blinn-Phong highlight. specular is its strength in [0, 1] (0, the
    // default, is matte: no highlight at all); shininess is the exponent in
    // [1, 255] (higher = a tighter, glossier spot). The highlight is the
    // lights' own color, added after the albedo (it is not tinted by the
    // surface), and both values are stored in 8 bits each.
    float specular = 0.0f;
    float shininess = 32.0f;
    // Shadows (only when the directional light has cast_shadows on): does
    // this draw darken what lies behind it from the light, and does it
    // receive the shadows of others? Both default on; turn casts_shadow off
    // for a draw that should not occlude (a ground plane, a sky dome) and
    // receives_shadow off for one that should stay evenly lit.
    bool casts_shadow = true;
    bool receives_shadow = true;
    // A draw lands in front of or behind the meshes already drawn as its
    // layer decides. Depth-tested (LEQUAL, written), back-face culled,
    // src-alpha blended - a translucent tint still writes depth (there is
    // no order-independent transparency), so draw translucent meshes last
    // (a higher layer) and expect painter's-order artifacts between them.
    // Keep depth testing but skip depth-buffer writes for alpha-blended
    // surfaces such as foliage. Such meshes should be submitted after
    // opaque geometry; transparent texels then reveal the opaque depth
    // buffer instead of hiding blocks behind the texture.
    bool depth_write = true;
    // Set only on packed voxel draws. The texture then contains the padded
    // tile sheet and each vertex's tile byte chooses its material.
    VoxelAtlasLayout voxel_atlas{};
};

// The placement of one draw: translation, UNIFORM scale, and a
// rotation as a yaw/pitch/roll Euler triple (radians). The mesh's
// local point p lands at
//     world = translation + scale * Ry(yaw) * Rx(pitch) * Rz(roll) * p
// with the standard right-hand-rule rotation matrices - the aircraft
// "heading, then tilt, then bank" reading: yaw turns the object about
// the world +Y axis, pitch tilts it about its own (already yawed) X
// axis, roll banks it about its own Z axis. (World +Y points DOWN on
// screen under the default Camera3D, like the 2D space.) Eulers, not a
// matrix or quaternion: the public API stays ws-plain (no math header
// in this surface); the flush bakes the 3x4 model matrix from these
// numbers per draw.
struct Transform3D {
    float translation[3] = {0.0f, 0.0f, 0.0f};
    float scale = 1.0f;  // uniform; <= 0 refuses the draw with a warn
    float yaw = 0.0f;
    float pitch = 0.0f;
    float roll = 0.0f;
};

// The scene light draw_mesh shades against: one directional light plus
// an ambient term (the classic minimal lighting model). dir does not
// need to be unit-length - set_light normalizes it; a zero vector
// refuses with a Status (no direction to light along) and keeps the
// previous light. A surface's lit factor is
//     ambient + (1 - ambient) * color * max(dot(normal, dir), 0)
// so at color 1 the range is exactly [ambient, 1]; a color above 1
// overdrives (the output clamps). Negative color channels clamp to 0.
struct Light3D {
    float dir[3] = {0.0f, -1.0f, 0.0f};  // the direction TO the light
                                         // (default: straight "up", world
                                         // -y; the shading is dot(normal,
                                         // dir), clamped at 0)
    float color[3] = {1.0f, 1.0f, 1.0f};  // linear rgb, [0, inf)
    float ambient = 0.25f;  // the flat floor every surface keeps, [0, 1]
    // Shadows from THIS light (the directional one; point lights cast none).
    // Opt-in: the renderer fits one orthographic shadow map to the frame's
    // shadow-casting meshes each frame and the lit factor of every receiving
    // surface is scaled by how much of the light reaches it (filtered, so
    // edges are soft). The map is fitted to the casters' bounds - one huge
    // caster (a big ground plane with casts_shadow left on) spends the map's
    // resolution on itself, so switch casts_shadow off for such draws.
    bool cast_shadows = false;
};

// A point light: a position in WORLD space that lights outward and fades to
// nothing at `radius` (smooth, squared falloff: (1 - d / radius)^2, clamped).
// Shaded exactly like the directional light - Lambert diffuse plus the
// material's Blinn-Phong highlight - and added to it. Point lights are
// FRAME-scoped (see add_point_light): immediate-mode, like a draw, so a
// light can follow whatever carries it.
struct PointLight3D {
    float position[3] = {0.0f, 0.0f, 0.0f};
    float color[3] = {1.0f, 1.0f, 1.0f};  // linear rgb, [0, inf)
    float radius = 200.0f;                // world units, > 0
};

// How many point lights one frame can carry (the shader's fixed array).
inline constexpr int kMaxPointLights = 8;

// --- the registry ------------------------------------------------------------------

// Uploads one mesh (CPU payload in, generation-counted handle out).
// Valid from on_setup() onward, like load_texture; synchronous.
// Failures - the r3d half of the ui error family (category "ui",
// codes append-only):
//   - no_app        : no renderer is alive (the headless contract)
//   - empty_mesh    : no vertices at all (an empty indices vector is
//                     legal - nothing draws)
//   - bad_index     : an index >= vertices.size() (corrupt data; the
//                     registry refuses it whole)
//   - gpu_upload    : the GPU buffer could not be created (see the log;
//                     the registry is left untouched)
// A failed create changes nothing; the caller's handle stays whatever
// it was. Indices beyond 3 that do not form whole triangles are NOT an
// error - the trailing partial triangle is dropped (a generator bug
// would otherwise take the whole draw down).
[[nodiscard]] ws::core::Result<Mesh> create_mesh(const MeshData& data);

// Kills a mesh the moment it returns: further draw_mesh calls with the
// handle warn once per frame and record nothing. Mesh{} (id 0) and
// unknown ids are a warned no-op returning the failure Status (an app
// double-destroying is a bug worth naming), a valid live handle
// returns success. The CPU registry frees at once; the GPU buffer
// retires through the same frames-in-flight queue the texture path
// uses, so a draw recorded earlier this frame - or one still in flight
// on the GPU - stays valid, and the slot may be reused immediately.
[[nodiscard]] ws::core::Status destroy_mesh(Mesh mesh);

// The packed-voxel registry mirrors create_mesh/destroy_mesh, including
// synchronous upload, all-or-nothing failure and frames-in-flight retirement.
// In addition to the errors above, invalid face/AO data returns
// bad_voxel_vertex (6009). Passing an id copied from the other mesh family's
// handle returns unknown_mesh and changes nothing.
[[nodiscard]] ws::core::Result<VoxelMesh> create_voxel_mesh(
    const VoxelMeshData& data);
[[nodiscard]] ws::core::Status destroy_voxel_mesh(VoxelMesh mesh);

// --- recording ---------------------------------------------------------------------

// Records one mesh draw against the CURRENT begin(Camera3D) block:
// valid only inside one (the 3D billboard rule verbatim - inside a 2D
// block or outside any block it warns once per frame and records
// nothing). Carries the caller's current layer and clip, the same
// (layer, camera epoch) sort keys the quad commands ride, so mesh and
// quad draws interleave in one stable painter's order per block. A
// stale/destroyed mesh, or a degenerate transform (scale <= 0), warns
// once per frame and records nothing - the draw is data until the
// frame ends, so refusing it here is the whole cost. Returns nothing
// (drop-safe, the r2d drawing-call convention: creates and destroys
// return Results, draws never did).
void draw_mesh(Mesh mesh, const Transform3D& transform,
               const MeshMaterial& material);

// The packed-voxel draw: the same camera/layer/clip, material, lighting,
// shadow and ordering contract as draw_mesh. The transform must restore the
// chunk origin. Draw calls remain drop-safe void; stale or wrong-family ids
// record nothing.
void draw_voxel_mesh(VoxelMesh mesh, const Transform3D& transform,
                     const MeshMaterial& material);

// The scene light for every mesh draw of the frame that follows. Not
// block-scoped: the one light serves the whole frame (the ambient
// floor plus one directional term is the entire model). A zero dir
// returns the bad_dir Status and keeps the previous light; alpha in
// the color has no alpha. Valid anywhere - it is scene state, not a
// draw (the same standing set_layer() keeps).
[[nodiscard]] ws::core::Status set_light(const Light3D& light);

// Adds one point light to THIS frame (between frame start and end, i.e.
// from on_update): it lights every mesh draw of the frame, whatever order
// the calls came in, and is forgotten when the frame ends - call it again
// next frame, the way you call draw_mesh. Unlike set_light's persistent
// directional light this is a draw-style submission, so a moving light is
// just a different position each frame.
// Failures (a refused light changes nothing; the ui error family):
//   - no_app          : no renderer is alive
//   - too_many_lights : kMaxPointLights are already in the frame
//   - bad_light       : a non-positive or non-finite radius, or a
//                       non-finite position/color
//   - outside_frame   : called outside a frame (the light would be
//                       forgotten before it was ever drawn)
[[nodiscard]] ws::core::Status add_point_light(const PointLight3D& light);

// --- generators --------------------------------------------------------------------

// The generator family - pure CPU, no renderer state, headless
// testable by construction. Every generator answers a closed,
// two-manifold-or-bounded mesh with OUTWARD unit normals and
// triangle-list indices, every triangle wound counter-clockwise seen
// from OUTSIDE (the mesh pipeline culls back faces; the suite pins the
// winding against the camera). Counts are pinned in the test suite.

// Axis-aligned cube, size across each axis (x/y/z extents, centered
// on the origin): 24 vertices (4 per face, flat normals), 36 indices.
// UVs map each face to the full [0,1]² (the texture repeats per face -
// the box unwrap's own convention, no per-face atlas offsets).
[[nodiscard]] MeshData generate_cube(float size);

// UV sphere, radius, stacks/sectors (rings of quads capped with
// triangles). rows = stacks + 1 latitude rings; sector_count around.
// Vertex count: (stacks - 1) * sectors + 2 poles. Normals are the
// normalized positions (the sphere's own). degenerate inputs (radius
// <= 0, stacks < 2, sectors < 3) return the empty MeshData (the
// caller's create_mesh then fails empty_mesh - one loud path, not
// two).
[[nodiscard]] MeshData generate_sphere(float radius, int stacks,
                                       int sectors);

// XZ plane (y = 0, normal +Y), half-extent `extent` each side
// (side = 2*extent), subdivided `subdivisions` per axis (>= 1; a
// smaller value clamps to 1). (subdivisions+1)² vertices, the tessell
// grid's own indices. The checker/ground-plate family.
[[nodiscard]] MeshData generate_plane(float extent, int subdivisions);

// Y-axis cylinder, radius, half-height (height = 2*half_height),
// radial `slices` (>= 3; smaller clamps to 3 - a cylinder needs three
// sides to enclose anything): side wall quads plus one center-fan cap
// per end, flat normals on the caps, smooth (shared-vertex) normals
// on the wall. UV: u = angle around, v = height up the wall; caps map
// the fan to a disc (polar u/v - radius to v, angle to u). radius
// <= 0 or half_height <= 0 returns the empty MeshData.
[[nodiscard]] MeshData generate_cylinder(float radius, float half_height,
                                         int slices);

}  // namespace ws::ui::r3d
