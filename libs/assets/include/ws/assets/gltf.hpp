#pragma once

// ws::assets - renderer-independent 3D asset data and import.
//
// The first importer is glTF 2.0 (.gltf and binary .glb). This API keeps
// source-format concepts as workspace-owned values: mesh primitives,
// scene/node hierarchy, PBR material inputs, images, skins and animation
// tracks. It does not create GPU objects or depend on ws::ui.
//
// Coordinates, units, winding and texture bytes are preserved as authored.
// Matrix storage is column-major, matching glTF's matrix convention.

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <ws/core/result.hpp>
#include <ws/image/image.hpp>

namespace ws::assets {

inline constexpr std::uint32_t kNoIndex = 0xFFFFFFFFu;

enum class ErrorCode : std::int32_t {
    invalid_argument = 1,
    io_error = 2,
    parse_failed = 3,
    invalid_document = 4,
    unsupported_feature = 5,
    resource_limit = 6,
    image_decode_failed = 7,
};

struct Vec2 {
    float x = 0.0f;
    float y = 0.0f;
};

struct Vec3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

struct Vec4 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float w = 0.0f;
};

struct Mat4 {
    // Column-major: values[column * 4 + row].
    std::array<float, 16> values{
        1.0f, 0.0f, 0.0f, 0.0f,
        0.0f, 1.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 1.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 1.0f,
    };
};

struct Bounds {
    Vec3 min{};
    Vec3 max{};
    bool valid = false;
};

enum class PrimitiveMode : std::uint8_t {
    points,
    lines,
    line_loop,
    line_strip,
    triangles,
    triangle_strip,
    triangle_fan,
};

struct Vertex {
    Vec3 position{};
    Vec3 normal{};
    Vec4 tangent{};
    Vec2 texcoord0{};
    Vec4 color0{1.0f, 1.0f, 1.0f, 1.0f};
    std::array<std::uint16_t, 4> joints0{};
    Vec4 weights0{};

    // Presence belongs to the primitive, not to each vertex. These members
    // are retained here for a self-contained, append-friendly vertex value.
    bool has_normal = false;
    bool has_tangent = false;
    bool has_texcoord0 = false;
    bool has_color0 = false;
    bool has_joints0 = false;
    bool has_weights0 = false;
};

struct MorphTarget {
    std::vector<Vec3> positions;
    std::vector<Vec3> normals;
    std::vector<Vec3> tangents;
};

struct VertexAttribute {
    // The original glTF attribute name (for example TEXCOORD_1 or _CUSTOM).
    std::string name;
    std::uint32_t set_index = 0;
    std::uint32_t components = 0;
    // Decoded floating-point values; normalized integer source attributes
    // are expanded to their normalized [0,1] or [-1,1] values.
    std::vector<float> values;
};

struct Primitive {
    PrimitiveMode mode = PrimitiveMode::triangles;
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;
    std::vector<MorphTarget> morph_targets;
    // Attributes not represented by Vertex's common convenience fields are
    // retained here, including extra UV/color/joint sets and custom semantics.
    std::vector<VertexAttribute> additional_attributes;
    std::uint32_t material_index = kNoIndex;
    Bounds bounds{};
};

struct Mesh {
    std::string name;
    std::vector<Primitive> primitives;
    std::vector<float> weights;
    std::vector<std::string> morph_target_names;
};

enum class Filter : std::uint16_t {
    unspecified = 0,
    nearest = 9728,
    linear = 9729,
    nearest_mipmap_nearest = 9984,
    linear_mipmap_nearest = 9985,
    nearest_mipmap_linear = 9986,
    linear_mipmap_linear = 9987,
};

enum class WrapMode : std::uint16_t {
    clamp_to_edge = 33071,
    mirrored_repeat = 33648,
    repeat = 10497,
};

struct Sampler {
    Filter mag_filter = Filter::unspecified;
    Filter min_filter = Filter::unspecified;
    WrapMode wrap_s = WrapMode::repeat;
    WrapMode wrap_t = WrapMode::repeat;
};

struct Texture {
    std::string name;
    std::uint32_t image_index = kNoIndex;
    std::uint32_t sampler_index = kNoIndex;
};

struct Image {
    std::string name;
    std::string mime_type;
    // Original encoded bytes are retained so renderers can upload the source
    // image without re-encoding it. decoded is populated when decode_images
    // is enabled in LoadOptions.
    std::vector<std::uint8_t> encoded_bytes;
    ws::image::Image decoded;
};

struct TextureTransform {
    Vec2 offset{};
    Vec2 scale{1.0f, 1.0f};
    float rotation = 0.0f;
    bool enabled = false;
};

struct TextureInfo {
    std::uint32_t texture_index = kNoIndex;
    std::uint32_t texcoord = 0;
    float strength = 1.0f;
    TextureTransform transform{};
};

enum class AlphaMode : std::uint8_t {
    opaque,
    mask,
    blend,
};

struct Material {
    std::string name;
    Vec4 base_color_factor{1.0f, 1.0f, 1.0f, 1.0f};
    float metallic_factor = 1.0f;
    float roughness_factor = 1.0f;
    TextureInfo base_color_texture{};
    TextureInfo metallic_roughness_texture{};
    TextureInfo normal_texture{};
    TextureInfo occlusion_texture{};
    TextureInfo emissive_texture{};
    Vec3 emissive_factor{};
    float alpha_cutoff = 0.5f;
    AlphaMode alpha_mode = AlphaMode::opaque;
    bool double_sided = false;
    bool unlit = false;
};

struct Node {
    std::string name;
    std::uint32_t parent_index = kNoIndex;
    std::vector<std::uint32_t> children;
    std::uint32_t mesh_index = kNoIndex;
    std::uint32_t skin_index = kNoIndex;
    std::uint32_t camera_index = kNoIndex;
    std::uint32_t light_index = kNoIndex;
    Mat4 local_transform{};
    std::vector<float> weights;
};

struct Scene {
    std::string name;
    std::vector<std::uint32_t> root_nodes;
};

struct Skin {
    std::string name;
    std::uint32_t skeleton_node = kNoIndex;
    std::vector<std::uint32_t> joints;
    std::vector<Mat4> inverse_bind_matrices;
};

enum class CameraType : std::uint8_t {
    perspective,
    orthographic,
};

struct Camera {
    std::string name;
    CameraType type = CameraType::perspective;
    float yfov = 0.785398163f;
    float aspect_ratio = 0.0f;
    float znear = 0.1f;
    float zfar = 0.0f;
    bool has_aspect_ratio = false;
    bool has_zfar = false;
    float xmag = 1.0f;
    float ymag = 1.0f;
};

enum class LightType : std::uint8_t {
    directional,
    point,
    spot,
};

struct Light {
    std::string name;
    LightType type = LightType::point;
    Vec3 color{1.0f, 1.0f, 1.0f};
    float intensity = 1.0f;
    float range = 0.0f;
    float inner_cone_angle = 0.0f;
    float outer_cone_angle = 0.785398163f;
};

enum class Interpolation : std::uint8_t {
    linear,
    step,
    cubic_spline,
};

enum class AnimationPath : std::uint8_t {
    translation,
    rotation,
    scale,
    weights,
};

struct AnimationSampler {
    Interpolation interpolation = Interpolation::linear;
    std::vector<float> input_times;
    // Packed scalar values. values_per_key includes all output components;
    // cubic-spline samplers retain the in-tangent/value/out-tangent triplets
    // in their original order.
    std::vector<float> output_values;
    std::uint32_t values_per_key = 0;
    std::uint32_t components_per_element = 0;
};

struct AnimationChannel {
    std::uint32_t sampler_index = kNoIndex;
    std::uint32_t target_node = kNoIndex;
    AnimationPath path = AnimationPath::translation;
};

struct Animation {
    std::string name;
    std::vector<AnimationSampler> samplers;
    std::vector<AnimationChannel> channels;
    float start_time = 0.0f;
    float end_time = 0.0f;
};

struct Model {
    std::string version;
    std::string generator;
    std::string copyright;
    std::uint32_t default_scene = kNoIndex;

    std::vector<Mesh> meshes;
    std::vector<Material> materials;
    std::vector<Image> images;
    std::vector<Texture> textures;
    std::vector<Sampler> samplers;
    std::vector<Node> nodes;
    std::vector<Scene> scenes;
    std::vector<Skin> skins;
    std::vector<Camera> cameras;
    std::vector<Light> lights;
    std::vector<Animation> animations;
};

struct LoadOptions {
    // Limits apply to decoded resource payloads: buffers use
    // max_resource_bytes, images use max_image_bytes, and all resources
    // share max_total_resource_bytes.
    std::size_t max_document_bytes = 128u * 1024u * 1024u;
    std::size_t max_resource_bytes = 256u * 1024u * 1024u;
    std::size_t max_total_resource_bytes = 512u * 1024u * 1024u;
    std::size_t max_image_bytes = 128u * 1024u * 1024u;
    bool decode_images = true;
};

// Loads a .gltf or .glb file. External buffers and images are resolved
// relative to the document's directory. Remote URLs are not fetched.
[[nodiscard]] ws::core::Result<Model> load_file(
    std::string_view path, LoadOptions options = {});

// Loads a complete .gltf/.glb document from memory. Embedded GLB buffers,
// data-URI buffers, and buffer-view images work without a path. Documents
// that reference external resources must use load_file().
[[nodiscard]] ws::core::Result<Model> load_memory(
    std::span<const std::uint8_t> encoded, LoadOptions options = {});

// Computes column-major world matrices for every node. Parent relationships
// are validated; a cycle or an out-of-range parent returns an error.
[[nodiscard]] ws::core::Result<std::vector<Mat4>> world_transforms(
    const Model& model);

[[nodiscard]] Mat4 multiply(const Mat4& a, const Mat4& b) noexcept;
[[nodiscard]] Vec3 transform_point(const Mat4& matrix, Vec3 point) noexcept;
[[nodiscard]] Vec3 transform_direction(const Mat4& matrix,
                                       Vec3 direction) noexcept;

}  // namespace ws::assets
