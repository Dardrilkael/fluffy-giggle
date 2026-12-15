#version 450
// Packed voxel shadow-map vertex shader. It shares VoxelVertex's position
// attribute and ShadowPush's placement with the other mesh families.

layout(push_constant) uniform PushConstants {
    mat4 light_vp;
    vec4 rotation;
    vec4 translation_scale;
} pc;

// The fourth component carries the UV bytes, unused by this depth-only stage.
layout(location = 0) in uvec4 a_pos;

vec3 rotate(vec4 q, vec3 v) {
    const vec3 t = 2.0 * cross(q.xyz, v);
    return v + q.w * t + cross(q.xyz, t);
}

void main() {
    const vec3 world = pc.translation_scale.xyz +
        pc.translation_scale.w * rotate(pc.rotation, vec3(a_pos.xyz));
    gl_Position = pc.light_vp * vec4(world, 1.0);
}
