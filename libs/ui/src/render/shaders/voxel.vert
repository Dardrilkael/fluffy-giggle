#version 450
// Packed voxel mesh (r3d) vertex shader. The 12-byte VoxelVertex is three
// integer chunk-local positions, two integer UV repeats, and the surface
// bytes (tile, face, AO, light). The draw transform restores the chunk origin.
// AO rides the existing normal varying's w component for the packed fragment
// path. Light remains reserved until Phase 5; the tile byte travels flat.

layout(push_constant) uniform PushConstants {
    mat4 vp;
    vec4 rotation;
    vec4 translation_scale;
} pc;

// One RGBA16 attribute covers the three positions and both UV bytes. Avoiding
// a three-component 16-bit vertex format also avoids an old-AMD driver crash.
layout(location = 0) in uvec4 a_pos_uv;
layout(location = 1) in uvec4 a_surface;

// Keeping AO in normal.w avoids the separate location-4 varying that lost
// the old-AMD reference device during extended streaming captures.
layout(location = 0) out vec4 v_normal_ao;
layout(location = 1) out vec2 v_uv;
layout(location = 2) out vec3 v_world;
layout(location = 3) flat out uint v_tile;

vec3 rotate(vec4 q, vec3 v) {
    const vec3 t = 2.0 * cross(q.xyz, v);
    return v + q.w * t + cross(q.xyz, t);
}

void main() {
    // Comment-tied to VoxelFace's public values: +X, -X, +Y, -Y, +Z, -Z.
    // create_voxel_mesh rejects every other face before an upload.
    const vec3 normals[6] = vec3[](
        vec3(1.0, 0.0, 0.0), vec3(-1.0, 0.0, 0.0),
        vec3(0.0, 1.0, 0.0), vec3(0.0, -1.0, 0.0),
        vec3(0.0, 0.0, 1.0), vec3(0.0, 0.0, -1.0));
    const vec3 pos = vec3(a_pos_uv.xyz);
    const vec3 world = pc.translation_scale.xyz +
        pc.translation_scale.w * rotate(pc.rotation, pos);
    gl_Position = pc.vp * vec4(world, 1.0);
    v_normal_ao = vec4(rotate(pc.rotation, normals[a_surface.y]),
                       float(a_surface.z));
    v_uv = vec2(uvec2(a_pos_uv.w & 255u, a_pos_uv.w >> 8u));
    v_world = world;
    v_tile = a_surface.x;
}
