// The cgltf implementation is private to ws::assets. No cgltf type crosses
// this translation unit or appears in a public header.
#if defined(_MSC_VER)
#pragma warning(push, 0)
#elif defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#endif
#define CGLTF_IMPLEMENTATION
#include <cgltf.h>
#if defined(_MSC_VER)
#pragma warning(pop)
#elif defined(__clang__)
#pragma clang diagnostic pop
#endif

#include <ws/assets/gltf.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <exception>
#include <fstream>
#include <functional>
#include <limits>
#include <memory>
#include <string>
#include <utility>

namespace ws::assets {
namespace {

[[nodiscard]] ws::core::unexpected<ws::core::Error> make_error(
    ErrorCode code, std::string message) {
    return ws::core::fail(static_cast<std::int32_t>(code), "assets",
                          std::move(message));
}

struct FileContext {
    const LoadOptions* options = nullptr;
    std::size_t total_resource_bytes = 0;
    std::string last_error;
};

[[nodiscard]] bool account_resource(FileContext& context,
                                    std::size_t byte_count,
                                    std::size_t per_resource_limit,
                                    std::string_view description,
                                    std::string& error) {
    if (byte_count > per_resource_limit) {
        error = std::string(description) +
                " exceeds the configured per-resource size limit";
        return false;
    }
    const std::size_t total_limit =
        context.options->max_total_resource_bytes;
    if (byte_count > total_limit -
                         std::min(context.total_resource_bytes, total_limit)) {
        error = "asset resources exceed the configured total size limit";
        return false;
    }
    context.total_resource_bytes += byte_count;
    return true;
}

[[nodiscard]] ws::core::Result<std::vector<std::uint8_t>> read_file_bytes(
    const std::string& path, std::size_t limit) {
    if (path.empty()) {
        return make_error(ErrorCode::invalid_argument, "file path is empty");
    }

    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) {
        return make_error(ErrorCode::io_error,
                          "could not open asset resource: " + path);
    }

    const std::streamoff end = file.tellg();
    if (end < 0) {
        return make_error(ErrorCode::io_error,
                          "could not determine asset resource size: " + path);
    }
    const auto size = static_cast<std::uintmax_t>(end);
    if (size > static_cast<std::uintmax_t>(limit) ||
        size > static_cast<std::uintmax_t>(
                   std::numeric_limits<std::size_t>::max())) {
        return make_error(ErrorCode::resource_limit,
                          "asset resource exceeds the configured size limit: " +
                              path);
    }

    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
    file.seekg(0, std::ios::beg);
    if (!bytes.empty() &&
        !file.read(reinterpret_cast<char*>(bytes.data()),
                    static_cast<std::streamsize>(bytes.size()))) {
        return make_error(ErrorCode::io_error,
                          "could not read asset resource: " + path);
    }
    return bytes;
}

[[nodiscard]] cgltf_result cgltf_read_file(
    const cgltf_memory_options*, const cgltf_file_options* file_options,
    const char* path, cgltf_size* size, void** data) {
    auto* context = static_cast<FileContext*>(file_options->user_data);
    if (context == nullptr || context->options == nullptr || path == nullptr ||
        size == nullptr || data == nullptr) {
        return cgltf_result_invalid_options;
    }
    const cgltf_size expected_size = *size;

    auto loaded = read_file_bytes(
        path, context->options->max_resource_bytes);
    if (!loaded) {
        context->last_error = loaded.error().message;
        return cgltf_result_io_error;
    }
    if (loaded->size() < expected_size) {
        context->last_error =
            "external buffer is shorter than its declared byteLength: " +
            std::string(path);
        return cgltf_result_io_error;
    }

    if (!account_resource(*context, loaded->size(),
                          context->options->max_resource_bytes,
                          "external buffer", context->last_error)) {
        return cgltf_result_io_error;
    }

    void* allocation = std::malloc(loaded->size() == 0 ? 1 : loaded->size());
    if (allocation == nullptr) {
        context->last_error = "out of memory while reading asset resource";
        return cgltf_result_out_of_memory;
    }
    if (!loaded->empty()) {
        std::memcpy(allocation, loaded->data(), loaded->size());
    }
    *size = loaded->size();
    *data = allocation;
    return cgltf_result_success;
}

void cgltf_release_file(const cgltf_memory_options*,
                        const cgltf_file_options*, void* data) {
    std::free(data);
}

[[nodiscard]] const char* cgltf_result_text(cgltf_result result) noexcept {
    switch (result) {
        case cgltf_result_success: return "success";
        case cgltf_result_data_too_short: return "data is too short";
        case cgltf_result_unknown_format: return "unknown or unsupported format";
        case cgltf_result_invalid_json: return "invalid JSON";
        case cgltf_result_invalid_gltf: return "invalid glTF document";
        case cgltf_result_invalid_options: return "invalid parser options";
        case cgltf_result_file_not_found: return "referenced file was not found";
        case cgltf_result_io_error: return "resource I/O failed";
        case cgltf_result_out_of_memory: return "out of memory";
        case cgltf_result_legacy_gltf: return "legacy glTF version is unsupported";
        default: return "unknown glTF parser error";
    }
}

[[nodiscard]] std::string parser_error(cgltf_result result,
                                       const FileContext& context) {
    std::string message = "glTF: ";
    message += cgltf_result_text(result);
    if (!context.last_error.empty()) {
        message += " (";
        message += context.last_error;
        message += ")";
    }
    return message;
}

[[nodiscard]] bool supported_required_extension(const char* extension) {
    if (extension == nullptr) return false;
    const std::string_view name(extension);
    return name == "KHR_materials_unlit" ||
           name == "KHR_texture_transform" ||
           name == "KHR_mesh_quantization" ||
           name == "KHR_lights_punctual";
}

[[nodiscard]] std::uint32_t as_index(cgltf_size value) noexcept {
    return value <= static_cast<cgltf_size>(
                        std::numeric_limits<std::uint32_t>::max())
               ? static_cast<std::uint32_t>(value)
               : kNoIndex;
}

[[nodiscard]] std::string copy_string(const char* value) {
    return value != nullptr ? std::string(value) : std::string{};
}

[[nodiscard]] bool unpack_floats(const cgltf_accessor* accessor,
                                 cgltf_size min_components,
                                 cgltf_size max_components,
                                 std::vector<float>& output,
                                 std::uint32_t& components,
                                 std::string& error_message) {
    if (accessor == nullptr) return true;
    const cgltf_size count = cgltf_num_components(accessor->type);
    if (count < min_components || count > max_components ||
        accessor->count == 0 ||
        accessor->count > std::numeric_limits<std::size_t>::max() / count) {
        error_message = "accessor has an unsupported shape or element count";
        return false;
    }
    const std::size_t total =
        static_cast<std::size_t>(accessor->count * count);
    output.resize(total);
    const cgltf_size written =
        cgltf_accessor_unpack_floats(accessor, output.data(), total);
    if (written != total) {
        error_message = "could not unpack accessor values";
        return false;
    }
    components = static_cast<std::uint32_t>(count);
    return true;
}

[[nodiscard]] bool unpack_vec3_array(const cgltf_accessor* accessor,
                                     std::vector<Vec3>& output,
                                     std::string& error_message) {
    if (accessor == nullptr) return true;
    std::vector<float> values;
    std::uint32_t components = 0;
    if (!unpack_floats(accessor, 3, 3, values, components, error_message)) {
        return false;
    }
    output.resize(accessor->count);
    for (std::size_t i = 0; i < output.size(); ++i) {
        output[i] = {values[i * 3], values[i * 3 + 1], values[i * 3 + 2]};
    }
    return true;
}

[[nodiscard]] PrimitiveMode primitive_mode(cgltf_primitive_type mode) {
    switch (mode) {
        case cgltf_primitive_type_points: return PrimitiveMode::points;
        case cgltf_primitive_type_lines: return PrimitiveMode::lines;
        case cgltf_primitive_type_line_loop: return PrimitiveMode::line_loop;
        case cgltf_primitive_type_line_strip: return PrimitiveMode::line_strip;
        case cgltf_primitive_type_triangle_strip: return PrimitiveMode::triangle_strip;
        case cgltf_primitive_type_triangle_fan: return PrimitiveMode::triangle_fan;
        case cgltf_primitive_type_triangles:
        case cgltf_primitive_type_invalid:
        default: return PrimitiveMode::triangles;
    }
}

[[nodiscard]] Bounds calculate_bounds(const std::vector<Vertex>& vertices) {
    Bounds bounds;
    if (vertices.empty()) return bounds;
    bounds.min = vertices.front().position;
    bounds.max = vertices.front().position;
    bounds.valid = true;
    for (const Vertex& vertex : vertices) {
        bounds.min.x = std::min(bounds.min.x, vertex.position.x);
        bounds.min.y = std::min(bounds.min.y, vertex.position.y);
        bounds.min.z = std::min(bounds.min.z, vertex.position.z);
        bounds.max.x = std::max(bounds.max.x, vertex.position.x);
        bounds.max.y = std::max(bounds.max.y, vertex.position.y);
        bounds.max.z = std::max(bounds.max.z, vertex.position.z);
    }
    return bounds;
}

[[nodiscard]] std::uint32_t texture_index(
    const cgltf_data* data, const cgltf_texture_view& view) {
    if (view.texture == nullptr) return kNoIndex;
    return as_index(cgltf_texture_index(data, view.texture));
}

[[nodiscard]] TextureInfo convert_texture_info(
    const cgltf_data* data, const cgltf_texture_view& source) {
    TextureInfo result;
    result.texture_index = texture_index(data, source);
    result.texcoord = source.texcoord >= 0
                          ? static_cast<std::uint32_t>(source.texcoord)
                          : 0u;
    result.strength = source.scale;
    if (source.has_transform) {
        result.transform.enabled = true;
        result.transform.offset = {source.transform.offset[0],
                                   source.transform.offset[1]};
        result.transform.scale = {source.transform.scale[0],
                                  source.transform.scale[1]};
        result.transform.rotation = source.transform.rotation;
        if (source.transform.has_texcoord && source.transform.texcoord >= 0) {
            result.texcoord =
                static_cast<std::uint32_t>(source.transform.texcoord);
        }
    }
    return result;
}

[[nodiscard]] bool decode_base64(std::string_view encoded,
                                 std::vector<std::uint8_t>& output) {
    output.clear();
    if ((encoded.size() & 3u) != 0u) return false;
    if (encoded.empty()) return true;

    std::array<std::int16_t, 256> table{};
    table.fill(-1);
    for (int i = 0; i < 26; ++i) {
        table[static_cast<std::size_t>('A' + i)] =
            static_cast<std::int16_t>(i);
        table[static_cast<std::size_t>('a' + i)] =
            static_cast<std::int16_t>(i + 26);
    }
    for (int i = 0; i < 10; ++i) {
        table[static_cast<std::size_t>('0' + i)] =
            static_cast<std::int16_t>(i + 52);
    }
    table[static_cast<std::size_t>('+')] = 62;
    table[static_cast<std::size_t>('/')] = 63;

    std::size_t padding = 0;
    if (encoded.back() == '=') {
        padding = 1;
        if (encoded.size() >= 2 && encoded[encoded.size() - 2] == '=') {
            padding = 2;
        }
    }
    const std::size_t data_size = encoded.size() - padding;
    if ((padding == 1 && data_size == 0) ||
        (padding == 2 && data_size < 2)) {
        return false;
    }

    std::uint32_t accumulator = 0;
    int bits = 0;
    output.reserve((encoded.size() / 4u) * 3u - padding);
    for (std::size_t i = 0; i < data_size; ++i) {
        const unsigned char ch = static_cast<unsigned char>(encoded[i]);
        const std::int16_t value = table[ch];
        if (value < 0) return false;

        accumulator = (accumulator << 6) |
                      static_cast<std::uint32_t>(value);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            output.push_back(static_cast<std::uint8_t>(
                (accumulator >> bits) & 0xFFu));
        }
    }

    // RFC 4648 requires the unused low bits in the final quantum to be zero;
    // accepting non-canonical tail bits can make distinct strings decode to
    // the same payload and hides malformed data URIs.
    if ((padding == 1 && (table[static_cast<unsigned char>(encoded[data_size - 1])] & 0x03) != 0) ||
        (padding == 2 && (table[static_cast<unsigned char>(encoded[data_size - 1])] & 0x0F) != 0)) {
        output.clear();
        return false;
    }

    return output.size() == (encoded.size() / 4u) * 3u - padding;
}
[[nodiscard]] ws::core::Result<std::vector<std::uint8_t>>
load_image_bytes(const cgltf_image& image, const std::string& source_path,
                 FileContext& context) {
    if (image.buffer_view != nullptr) {
        const std::uint8_t* bytes =
            cgltf_buffer_view_data(image.buffer_view);
        if (bytes == nullptr || image.buffer_view->size == 0) {
            return make_error(ErrorCode::invalid_document,
                              "glTF image bufferView has no data");
        }
        if (image.buffer_view->size > context.options->max_image_bytes) {
            return make_error(ErrorCode::resource_limit,
                              "embedded image exceeds the configured image size limit");
        }
        // The containing buffer has already been charged against the
        // aggregate resource budget; do not count this view a second time.
        return std::vector<std::uint8_t>(
            bytes, bytes + image.buffer_view->size);
    }

    if (image.uri == nullptr || image.uri[0] == '\0') {
        return make_error(ErrorCode::invalid_document,
                          "glTF image has neither a URI nor a bufferView");
    }

    const std::string uri(image.uri);
    if (uri.rfind("data:", 0) == 0) {
        const std::size_t comma = uri.find(',');
        if (comma == std::string::npos ||
            uri.substr(0, comma).find(";base64") == std::string::npos) {
            return make_error(ErrorCode::unsupported_feature,
                              "only base64 data URIs are supported for images");
        }
        const std::string_view payload(uri.data() + comma + 1,
                                            uri.size() - comma - 1);
        if ((payload.size() & 3u) != 0u) {
            return make_error(ErrorCode::invalid_document,
                              "glTF image data URI contains invalid base64");
        }
        std::size_t padding = 0;
        if (!payload.empty() && payload.back() == '=') {
            padding = 1;
            if (payload.size() >= 2 && payload[payload.size() - 2] == '=') {
                padding = 2;
            }
        }
        const std::size_t decoded_size =
            (payload.size() / 4u) * 3u - padding;
        std::string limit_error;
        if (!account_resource(context, decoded_size,
                              context.options->max_image_bytes,
                              "data-URI image", limit_error)) {
            return make_error(ErrorCode::resource_limit,
                              std::move(limit_error));
        }

        std::vector<std::uint8_t> bytes;
        if (!decode_base64(payload, bytes)) {
            return make_error(ErrorCode::invalid_document,
                              "glTF image data URI contains invalid base64");
        }
        return bytes;
    }

    if (source_path.empty()) {
        return make_error(ErrorCode::io_error,
                          "in-memory glTF references an external image: " + uri);
    }
    if (uri.find("://") != std::string::npos) {
        return make_error(ErrorCode::unsupported_feature,
                          "remote image URLs are not fetched: " + uri);
    }

    std::string decoded_uri = uri;
    (void)cgltf_decode_uri(decoded_uri.data());
    const std::filesystem::path base =
        std::filesystem::path(source_path).parent_path();
    const std::filesystem::path resolved =
        base / std::filesystem::u8path(decoded_uri);
    auto bytes = read_file_bytes(resolved.string(),
                                 context.options->max_image_bytes);
    if (!bytes) return ws::core::unexpected<ws::core::Error>(bytes.error());

    std::string limit_error;
    if (!account_resource(context, bytes->size(),
                          context.options->max_image_bytes,
                          "external image", limit_error)) {
        return make_error(ErrorCode::resource_limit, std::move(limit_error));
    }
    return bytes;
}

[[nodiscard]] ws::core::Result<Model> convert_document(
    const cgltf_data& source, const std::string& source_path,
    FileContext& context) {
    if (source.asset.version == nullptr ||
        std::string_view(source.asset.version) != "2.0") {
        return make_error(ErrorCode::unsupported_feature,
                          "only glTF 2.0 assets are supported");
    }

    for (cgltf_size i = 0; i < source.extensions_required_count; ++i) {
        const char* extension = source.extensions_required[i];
        if (!supported_required_extension(extension)) {
            return make_error(
                ErrorCode::unsupported_feature,
                "unsupported required glTF extension: " +
                    copy_string(extension));
        }
    }

    for (cgltf_size i = 0; i < source.buffer_views_count; ++i) {
        if (source.buffer_views[i].has_meshopt_compression) {
            return make_error(ErrorCode::unsupported_feature,
                              "EXT_meshopt_compression decoding is not available");
        }
    }

    Model model;
    model.version = copy_string(source.asset.version);
    model.generator = copy_string(source.asset.generator);
    model.copyright = copy_string(source.asset.copyright);
    if (source.scene != nullptr) {
        model.default_scene =
            as_index(cgltf_scene_index(&source, source.scene));
    }

    model.images.reserve(source.images_count);
    for (cgltf_size i = 0; i < source.images_count; ++i) {
        const cgltf_image& from = source.images[i];
        auto encoded = load_image_bytes(from, source_path, context);
        if (!encoded) {
            return ws::core::unexpected<ws::core::Error>(encoded.error());
        }
        Image image;
        image.name = copy_string(from.name);
        image.mime_type = copy_string(from.mime_type);
        image.encoded_bytes = std::move(*encoded);
        if (context.options->decode_images) {
            auto decoded = ws::image::load_memory(image.encoded_bytes);
            if (!decoded) {
                return make_error(
                    ErrorCode::image_decode_failed,
                    "could not decode glTF image '" + image.name + "': " +
                        decoded.error().message);
            }
            image.decoded = std::move(*decoded);
        }
        model.images.push_back(std::move(image));
    }

    model.samplers.reserve(source.samplers_count);
    for (cgltf_size i = 0; i < source.samplers_count; ++i) {
        const cgltf_sampler& from = source.samplers[i];
        Sampler sampler;
        sampler.mag_filter = static_cast<Filter>(from.mag_filter);
        sampler.min_filter = static_cast<Filter>(from.min_filter);
        sampler.wrap_s = static_cast<WrapMode>(from.wrap_s);
        sampler.wrap_t = static_cast<WrapMode>(from.wrap_t);
        model.samplers.push_back(sampler);
    }

    model.textures.reserve(source.textures_count);
    for (cgltf_size i = 0; i < source.textures_count; ++i) {
        const cgltf_texture& from = source.textures[i];
        Texture texture;
        texture.name = copy_string(from.name);
        const cgltf_image* image = from.image;
        if (image == nullptr && from.has_basisu) image = from.basisu_image;
        if (image == nullptr && from.has_webp) image = from.webp_image;
        if (image != nullptr) {
            texture.image_index =
                as_index(cgltf_image_index(&source, image));
        }
        if (from.sampler != nullptr) {
            texture.sampler_index =
                as_index(cgltf_sampler_index(&source, from.sampler));
        }
        model.textures.push_back(std::move(texture));
    }

    model.materials.reserve(source.materials_count);
    for (cgltf_size i = 0; i < source.materials_count; ++i) {
        const cgltf_material& from = source.materials[i];
        Material material;
        material.name = copy_string(from.name);
        material.unlit = from.unlit != 0;
        material.double_sided = from.double_sided != 0;
        material.alpha_cutoff = from.alpha_cutoff;
        switch (from.alpha_mode) {
            case cgltf_alpha_mode_mask: material.alpha_mode = AlphaMode::mask; break;
            case cgltf_alpha_mode_blend: material.alpha_mode = AlphaMode::blend; break;
            case cgltf_alpha_mode_opaque:
            default: material.alpha_mode = AlphaMode::opaque; break;
        }
        if (from.has_pbr_metallic_roughness) {
            const auto& pbr = from.pbr_metallic_roughness;
            material.base_color_factor = {
                pbr.base_color_factor[0], pbr.base_color_factor[1],
                pbr.base_color_factor[2], pbr.base_color_factor[3]};
            material.metallic_factor = pbr.metallic_factor;
            material.roughness_factor = pbr.roughness_factor;
            material.base_color_texture =
                convert_texture_info(&source, pbr.base_color_texture);
            material.metallic_roughness_texture =
                convert_texture_info(&source, pbr.metallic_roughness_texture);
        }
        material.normal_texture =
            convert_texture_info(&source, from.normal_texture);
        material.occlusion_texture =
            convert_texture_info(&source, from.occlusion_texture);
        material.emissive_texture =
            convert_texture_info(&source, from.emissive_texture);
        material.emissive_factor = {from.emissive_factor[0],
                                    from.emissive_factor[1],
                                    from.emissive_factor[2]};
        model.materials.push_back(std::move(material));
    }

    model.meshes.reserve(source.meshes_count);
    for (cgltf_size mesh_index = 0; mesh_index < source.meshes_count;
         ++mesh_index) {
        const cgltf_mesh& from_mesh = source.meshes[mesh_index];
        Mesh mesh;
        mesh.name = copy_string(from_mesh.name);
        if (from_mesh.weights != nullptr) {
            mesh.weights.assign(from_mesh.weights,
                                from_mesh.weights + from_mesh.weights_count);
        }
        for (cgltf_size i = 0; i < from_mesh.target_names_count; ++i) {
            mesh.morph_target_names.push_back(
                copy_string(from_mesh.target_names[i]));
        }
        mesh.primitives.reserve(from_mesh.primitives_count);

        for (cgltf_size primitive_index = 0;
             primitive_index < from_mesh.primitives_count; ++primitive_index) {
            const cgltf_primitive& from = from_mesh.primitives[primitive_index];
            if (from.has_draco_mesh_compression) {
                return make_error(ErrorCode::unsupported_feature,
                                  "KHR_draco_mesh_compression decoding is not available");
            }

            const cgltf_accessor* positions =
                cgltf_find_accessor(&from, cgltf_attribute_type_position, 0);
            if (positions == nullptr) {
                return make_error(ErrorCode::invalid_document,
                                  "mesh primitive has no POSITION attribute");
            }
            Primitive primitive;
            primitive.mode = primitive_mode(from.type);
            primitive.material_index =
                from.material != nullptr
                    ? as_index(cgltf_material_index(&source, from.material))
                    : kNoIndex;

            std::vector<float> position_values;
            std::uint32_t position_components = 0;
            std::string unpack_error;
            if (!unpack_floats(positions, 3, 3, position_values,
                               position_components, unpack_error)) {
                return make_error(ErrorCode::invalid_document,
                                  "POSITION: " + unpack_error);
            }

            const cgltf_accessor* normals =
                cgltf_find_accessor(&from, cgltf_attribute_type_normal, 0);
            const cgltf_accessor* tangents =
                cgltf_find_accessor(&from, cgltf_attribute_type_tangent, 0);
            const cgltf_accessor* texcoords =
                cgltf_find_accessor(&from, cgltf_attribute_type_texcoord, 0);
            const cgltf_accessor* colors =
                cgltf_find_accessor(&from, cgltf_attribute_type_color, 0);
            const cgltf_accessor* joints =
                cgltf_find_accessor(&from, cgltf_attribute_type_joints, 0);
            const cgltf_accessor* weights =
                cgltf_find_accessor(&from, cgltf_attribute_type_weights, 0);

            std::vector<float> normal_values, tangent_values, texcoord_values;
            std::vector<float> color_values, joint_values, weight_values;
            std::uint32_t normal_components = 0, tangent_components = 0;
            std::uint32_t texcoord_components = 0, color_components = 0;
            std::uint32_t joint_components = 0, weight_components = 0;

            const auto unpack_optional = [&](const cgltf_accessor* accessor,
                                            cgltf_size min_components,
                                            cgltf_size max_components,
                                            std::vector<float>& values,
                                            std::uint32_t& components,
                                            const char* name) -> bool {
                std::string message;
                if (!unpack_floats(accessor, min_components, max_components,
                                   values, components, message)) {
                    unpack_error = std::string(name) + ": " + message;
                    return false;
                }
                if (accessor != nullptr && accessor->count != positions->count) {
                    unpack_error = std::string(name) +
                                   " accessor count does not match POSITION";
                    return false;
                }
                return true;
            };

            if (!unpack_optional(normals, 3, 3, normal_values,
                                 normal_components, "NORMAL") ||
                !unpack_optional(tangents, 4, 4, tangent_values,
                                 tangent_components, "TANGENT") ||
                !unpack_optional(texcoords, 2, 2, texcoord_values,
                                 texcoord_components, "TEXCOORD_0") ||
                !unpack_optional(colors, 3, 4, color_values,
                                 color_components, "COLOR_0") ||
                !unpack_optional(joints, 4, 4, joint_values,
                                 joint_components, "JOINTS_0") ||
                !unpack_optional(weights, 4, 4, weight_values,
                                 weight_components, "WEIGHTS_0")) {
                return make_error(ErrorCode::invalid_document, unpack_error);
            }

            primitive.vertices.resize(positions->count);

            // Keep every other vertex attribute instead of throwing away
            // secondary UV/color/joint sets or application-defined semantics.
            for (cgltf_size attribute_index = 0;
                 attribute_index < from.attributes_count; ++attribute_index) {
                const cgltf_attribute& attribute =
                    from.attributes[attribute_index];
                const bool represented_by_vertex =
                    (attribute.type == cgltf_attribute_type_position &&
                     attribute.index == 0) ||
                    (attribute.type == cgltf_attribute_type_normal &&
                     attribute.index == 0) ||
                    (attribute.type == cgltf_attribute_type_tangent &&
                     attribute.index == 0) ||
                    (attribute.type == cgltf_attribute_type_texcoord &&
                     attribute.index == 0) ||
                    (attribute.type == cgltf_attribute_type_color &&
                     attribute.index == 0) ||
                    (attribute.type == cgltf_attribute_type_joints &&
                     attribute.index == 0) ||
                    (attribute.type == cgltf_attribute_type_weights &&
                     attribute.index == 0);
                if (represented_by_vertex) continue;
                if (attribute.data == nullptr) {
                    return make_error(ErrorCode::invalid_document,
                                      "vertex attribute has no accessor");
                }

                VertexAttribute preserved;
                preserved.name = copy_string(attribute.name);
                preserved.set_index =
                    attribute.index >= 0
                        ? static_cast<std::uint32_t>(attribute.index)
                        : 0u;
                if (!unpack_floats(attribute.data, 1, 16,
                                   preserved.values, preserved.components,
                                   unpack_error)) {
                    return make_error(
                        ErrorCode::invalid_document,
                        "additional vertex attribute '" + preserved.name +
                            "': " + unpack_error);
                }
                if (attribute.data->count != positions->count) {
                    return make_error(
                        ErrorCode::invalid_document,
                        "additional vertex attribute '" + preserved.name +
                            "' count does not match POSITION");
                }
                primitive.additional_attributes.push_back(
                    std::move(preserved));
            }
            for (std::size_t i = 0; i < primitive.vertices.size(); ++i) {
                Vertex& vertex = primitive.vertices[i];
                vertex.position = {position_values[i * 3],
                                   position_values[i * 3 + 1],
                                   position_values[i * 3 + 2]};
                if (normals != nullptr) {
                    vertex.normal = {normal_values[i * 3],
                                     normal_values[i * 3 + 1],
                                     normal_values[i * 3 + 2]};
                    vertex.has_normal = true;
                }
                if (tangents != nullptr) {
                    vertex.tangent = {tangent_values[i * 4],
                                       tangent_values[i * 4 + 1],
                                       tangent_values[i * 4 + 2],
                                       tangent_values[i * 4 + 3]};
                    vertex.has_tangent = true;
                }
                if (texcoords != nullptr) {
                    vertex.texcoord0 = {texcoord_values[i * 2],
                                        texcoord_values[i * 2 + 1]};
                    vertex.has_texcoord0 = true;
                }
                if (colors != nullptr) {
                    const std::size_t offset = i * color_components;
                    vertex.color0 = {color_values[offset],
                                     color_values[offset + 1],
                                     color_values[offset + 2],
                                     color_components == 4
                                         ? color_values[offset + 3]
                                         : 1.0f};
                    vertex.has_color0 = true;
                }
                if (joints != nullptr) {
                    const std::size_t offset = i * 4;
                    for (std::size_t c = 0; c < 4; ++c) {
                        const float value = std::clamp(
                            joint_values[offset + c], 0.0f, 65535.0f);
                        vertex.joints0[c] =
                            static_cast<std::uint16_t>(value);
                    }
                    vertex.has_joints0 = true;
                }
                if (weights != nullptr) {
                    const std::size_t offset = i * 4;
                    vertex.weights0 = {weight_values[offset],
                                       weight_values[offset + 1],
                                       weight_values[offset + 2],
                                       weight_values[offset + 3]};
                    vertex.has_weights0 = true;
                }
            }

            if (from.indices != nullptr) {
                if (from.indices->type != cgltf_type_scalar) {
                    return make_error(ErrorCode::invalid_document,
                                      "primitive indices accessor is not scalar");
                }
                primitive.indices.resize(from.indices->count);
                const cgltf_size unpacked = cgltf_accessor_unpack_indices(
                    from.indices, primitive.indices.data(),
                    sizeof(std::uint32_t), primitive.indices.size());
                if (unpacked != primitive.indices.size()) {
                    return make_error(
                        ErrorCode::unsupported_feature,
                        "could not unpack primitive indices (sparse index accessors are unsupported)");
                }
            } else {
                primitive.indices.resize(primitive.vertices.size());
                for (std::size_t i = 0; i < primitive.indices.size(); ++i) {
                    if (i > std::numeric_limits<std::uint32_t>::max()) {
                        return make_error(ErrorCode::resource_limit,
                                          "primitive has too many vertices");
                    }
                    primitive.indices[i] = static_cast<std::uint32_t>(i);
                }
            }
            for (const std::uint32_t index : primitive.indices) {
                if (index >= primitive.vertices.size()) {
                    return make_error(ErrorCode::invalid_document,
                                      "primitive index is outside the vertex array");
                }
            }

            primitive.morph_targets.reserve(from.targets_count);
            for (cgltf_size target_index = 0;
                 target_index < from.targets_count; ++target_index) {
                const cgltf_morph_target& source_target =
                    from.targets[target_index];
                MorphTarget target;
                for (cgltf_size attribute_index = 0;
                     attribute_index < source_target.attributes_count;
                     ++attribute_index) {
                    const cgltf_attribute& attribute =
                        source_target.attributes[attribute_index];
                    if (attribute.data == nullptr ||
                        attribute.data->count != positions->count) {
                        return make_error(
                            ErrorCode::invalid_document,
                            "morph target attribute is missing or has a vertex count mismatch");
                    }
                    if (attribute.type == cgltf_attribute_type_position) {
                        if (!unpack_vec3_array(attribute.data, target.positions,
                                               unpack_error)) {
                            return make_error(ErrorCode::invalid_document,
                                              "morph POSITION: " + unpack_error);
                        }
                    } else if (attribute.type == cgltf_attribute_type_normal) {
                        if (!unpack_vec3_array(attribute.data, target.normals,
                                               unpack_error)) {
                            return make_error(ErrorCode::invalid_document,
                                              "morph NORMAL: " + unpack_error);
                        }
                    } else if (attribute.type == cgltf_attribute_type_tangent) {
                        if (!unpack_vec3_array(attribute.data, target.tangents,
                                               unpack_error)) {
                            return make_error(ErrorCode::invalid_document,
                                              "morph TANGENT: " + unpack_error);
                        }
                    }
                }
                primitive.morph_targets.push_back(std::move(target));
            }

            primitive.bounds = calculate_bounds(primitive.vertices);
            mesh.primitives.push_back(std::move(primitive));
        }
        model.meshes.push_back(std::move(mesh));
    }

    model.nodes.reserve(source.nodes_count);
    for (cgltf_size i = 0; i < source.nodes_count; ++i) {
        const cgltf_node& from = source.nodes[i];
        Node node;
        node.name = copy_string(from.name);
        if (from.parent != nullptr) {
            node.parent_index = as_index(cgltf_node_index(&source, from.parent));
        }
        node.mesh_index =
            from.mesh != nullptr ? as_index(cgltf_mesh_index(&source, from.mesh))
                                 : kNoIndex;
        node.skin_index =
            from.skin != nullptr ? as_index(cgltf_skin_index(&source, from.skin))
                                 : kNoIndex;
        node.camera_index =
            from.camera != nullptr
                ? as_index(cgltf_camera_index(&source, from.camera))
                : kNoIndex;
        node.light_index =
            from.light != nullptr ? as_index(cgltf_light_index(&source, from.light))
                                  : kNoIndex;
        node.children.reserve(from.children_count);
        for (cgltf_size child = 0; child < from.children_count; ++child) {
            node.children.push_back(
                as_index(cgltf_node_index(&source, from.children[child])));
        }
        cgltf_node_transform_local(&from, node.local_transform.values.data());
        if (from.weights != nullptr) {
            node.weights.assign(from.weights, from.weights + from.weights_count);
        }
        model.nodes.push_back(std::move(node));
    }

    model.scenes.reserve(source.scenes_count);
    for (cgltf_size i = 0; i < source.scenes_count; ++i) {
        const cgltf_scene& from = source.scenes[i];
        Scene scene;
        scene.name = copy_string(from.name);
        scene.root_nodes.reserve(from.nodes_count);
        for (cgltf_size root = 0; root < from.nodes_count; ++root) {
            scene.root_nodes.push_back(
                as_index(cgltf_node_index(&source, from.nodes[root])));
        }
        model.scenes.push_back(std::move(scene));
    }

    model.skins.reserve(source.skins_count);
    for (cgltf_size i = 0; i < source.skins_count; ++i) {
        const cgltf_skin& from = source.skins[i];
        Skin skin;
        skin.name = copy_string(from.name);
        if (from.skeleton != nullptr) {
            skin.skeleton_node =
                as_index(cgltf_node_index(&source, from.skeleton));
        }
        skin.joints.reserve(from.joints_count);
        for (cgltf_size joint = 0; joint < from.joints_count; ++joint) {
            skin.joints.push_back(
                as_index(cgltf_node_index(&source, from.joints[joint])));
        }
        skin.inverse_bind_matrices.resize(from.joints_count);
        if (from.inverse_bind_matrices != nullptr) {
            std::vector<float> matrices;
            std::uint32_t components = 0;
            if (!unpack_floats(from.inverse_bind_matrices, 16, 16, matrices,
                               components, unpack_error)) {
                return make_error(ErrorCode::invalid_document,
                                  "inverse bind matrices: " + unpack_error);
            }
            if (matrices.size() != from.joints_count * 16) {
                return make_error(ErrorCode::invalid_document,
                                  "inverse bind matrix count does not match joints");
            }
            for (std::size_t matrix = 0; matrix < from.joints_count; ++matrix) {
                std::copy_n(matrices.data() + matrix * 16, 16,
                            skin.inverse_bind_matrices[matrix].values.data());
            }
        }
        model.skins.push_back(std::move(skin));
    }

    model.cameras.reserve(source.cameras_count);
    for (cgltf_size i = 0; i < source.cameras_count; ++i) {
        const cgltf_camera& from = source.cameras[i];
        Camera camera;
        camera.name = copy_string(from.name);
        if (from.type == cgltf_camera_type_orthographic) {
            camera.type = CameraType::orthographic;
            camera.xmag = from.data.orthographic.xmag;
            camera.ymag = from.data.orthographic.ymag;
            camera.znear = from.data.orthographic.znear;
            camera.zfar = from.data.orthographic.zfar;
            camera.has_zfar = true;
        } else if (from.type == cgltf_camera_type_perspective) {
            camera.type = CameraType::perspective;
            camera.yfov = from.data.perspective.yfov;
            camera.has_aspect_ratio = from.data.perspective.has_aspect_ratio != 0;
            camera.aspect_ratio = from.data.perspective.aspect_ratio;
            camera.znear = from.data.perspective.znear;
            camera.has_zfar = from.data.perspective.has_zfar != 0;
            camera.zfar = from.data.perspective.zfar;
        }
        model.cameras.push_back(camera);
    }

    model.lights.reserve(source.lights_count);
    for (cgltf_size i = 0; i < source.lights_count; ++i) {
        const cgltf_light& from = source.lights[i];
        Light light;
        light.name = copy_string(from.name);
        light.color = {from.color[0], from.color[1], from.color[2]};
        light.intensity = from.intensity;
        light.range = from.range;
        light.inner_cone_angle = from.spot_inner_cone_angle;
        light.outer_cone_angle = from.spot_outer_cone_angle;
        switch (from.type) {
            case cgltf_light_type_directional: light.type = LightType::directional; break;
            case cgltf_light_type_spot: light.type = LightType::spot; break;
            case cgltf_light_type_point:
            default: light.type = LightType::point; break;
        }
        model.lights.push_back(std::move(light));
    }

    model.animations.reserve(source.animations_count);
    for (cgltf_size i = 0; i < source.animations_count; ++i) {
        const cgltf_animation& from = source.animations[i];
        Animation animation;
        animation.name = copy_string(from.name);
        animation.samplers.reserve(from.samplers_count);
        animation.start_time = std::numeric_limits<float>::max();
        animation.end_time = std::numeric_limits<float>::lowest();

        for (cgltf_size sampler_index = 0;
             sampler_index < from.samplers_count; ++sampler_index) {
            const cgltf_animation_sampler& from_sampler =
                from.samplers[sampler_index];
            if (from_sampler.input == nullptr || from_sampler.output == nullptr) {
                return make_error(ErrorCode::invalid_document,
                                  "animation sampler is missing input or output");
            }

            AnimationSampler sampler;
            switch (from_sampler.interpolation) {
                case cgltf_interpolation_type_step:
                    sampler.interpolation = Interpolation::step;
                    break;
                case cgltf_interpolation_type_cubic_spline:
                    sampler.interpolation = Interpolation::cubic_spline;
                    break;
                case cgltf_interpolation_type_linear:
                default:
                    sampler.interpolation = Interpolation::linear;
                    break;
            }

            std::uint32_t time_components = 0;
            if (!unpack_floats(from_sampler.input, 1, 1,
                               sampler.input_times, time_components,
                               unpack_error)) {
                return make_error(ErrorCode::invalid_document,
                                  "animation input: " + unpack_error);
            }
            sampler.components_per_element =
                static_cast<std::uint32_t>(
                    cgltf_num_components(from_sampler.output->type));
            if (sampler.input_times.empty() ||
                sampler.components_per_element == 0 ||
                from_sampler.output->count % sampler.input_times.size() != 0) {
                return make_error(ErrorCode::invalid_document,
                                  "animation sampler input/output counts do not match");
            }
            const std::size_t output_elements =
                from_sampler.output->count *
                sampler.components_per_element;
            sampler.values_per_key = static_cast<std::uint32_t>(
                output_elements / sampler.input_times.size());
            std::uint32_t output_components = 0;
            if (!unpack_floats(from_sampler.output,
                               sampler.components_per_element,
                               sampler.components_per_element,
                               sampler.output_values, output_components,
                               unpack_error)) {
                return make_error(ErrorCode::invalid_document,
                                  "animation output: " + unpack_error);
            }
            for (const float time : sampler.input_times) {
                animation.start_time = std::min(animation.start_time, time);
                animation.end_time = std::max(animation.end_time, time);
            }
            animation.samplers.push_back(std::move(sampler));
        }

        animation.channels.reserve(from.channels_count);
        for (cgltf_size channel_index = 0;
             channel_index < from.channels_count; ++channel_index) {
            const cgltf_animation_channel& from_channel =
                from.channels[channel_index];
            if (from_channel.sampler == nullptr ||
                from_channel.target_node == nullptr) {
                return make_error(ErrorCode::invalid_document,
                                  "animation channel is missing sampler or target node");
            }
            AnimationChannel channel;
            channel.sampler_index = static_cast<std::uint32_t>(
                from_channel.sampler - from.samplers);
            channel.target_node =
                as_index(cgltf_node_index(&source, from_channel.target_node));
            switch (from_channel.target_path) {
                case cgltf_animation_path_type_rotation:
                    channel.path = AnimationPath::rotation;
                    break;
                case cgltf_animation_path_type_scale:
                    channel.path = AnimationPath::scale;
                    break;
                case cgltf_animation_path_type_weights:
                    channel.path = AnimationPath::weights;
                    break;
                case cgltf_animation_path_type_translation:
                default:
                    channel.path = AnimationPath::translation;
                    break;
            }
            animation.channels.push_back(channel);
        }
        if (animation.start_time == std::numeric_limits<float>::max()) {
            animation.start_time = 0.0f;
            animation.end_time = 0.0f;
        }
        model.animations.push_back(std::move(animation));
    }

    auto transforms = world_transforms(model);
    if (!transforms) {
        return ws::core::unexpected<ws::core::Error>(transforms.error());
    }
    return model;
}

[[nodiscard]] ws::core::Result<Model> load_document(
    std::span<const std::uint8_t> encoded, const std::string& source_path,
    LoadOptions options) {
    if (encoded.empty()) {
        return make_error(ErrorCode::invalid_argument,
                          "encoded glTF document is empty");
    }
    if (encoded.size() > options.max_document_bytes) {
        return make_error(ErrorCode::resource_limit,
                          "glTF document exceeds the configured size limit");
    }
    if (options.max_resource_bytes == 0 ||
        options.max_total_resource_bytes == 0 ||
        options.max_image_bytes == 0) {
        return make_error(ErrorCode::invalid_argument,
                          "resource size limits must be greater than zero");
    }

    FileContext context;
    context.options = &options;

    cgltf_options parser_options{};
    parser_options.file.read = &cgltf_read_file;
    parser_options.file.release = &cgltf_release_file;
    parser_options.file.user_data = &context;

    cgltf_data* parsed_raw = nullptr;
    const cgltf_result parse_result =
        cgltf_parse(&parser_options, encoded.data(), encoded.size(),
                    &parsed_raw);
    if (parse_result != cgltf_result_success) {
        return make_error(ErrorCode::parse_failed,
                          parser_error(parse_result, context));
    }
    std::unique_ptr<cgltf_data, decltype(&cgltf_free)> parsed(
        parsed_raw, &cgltf_free);

    // cgltf's file callback charges external resources as they are read.
    // Charge GLB BIN chunks and data-URI buffers here as well, so caller
    // limits apply uniformly regardless of the glTF storage representation.
    for (cgltf_size i = 0; i < parsed->buffers_count; ++i) {
        const cgltf_buffer& buffer = parsed->buffers[i];
        const bool embedded = buffer.uri == nullptr ||
                              std::string_view(buffer.uri).rfind("data:", 0) == 0;
        if (!embedded) continue;

        std::string limit_error;
        if (!account_resource(context, static_cast<std::size_t>(buffer.size),
                              options.max_resource_bytes, "embedded buffer",
                              limit_error)) {
            return make_error(ErrorCode::resource_limit,
                              std::move(limit_error));
        }
    }

    const char* path = source_path.empty() ? nullptr : source_path.c_str();
    const cgltf_result buffer_result =
        cgltf_load_buffers(&parser_options, parsed.get(), path);
    if (buffer_result != cgltf_result_success) {
        return make_error(ErrorCode::io_error,
                          parser_error(buffer_result, context));
    }

    const cgltf_result validation_result = cgltf_validate(parsed.get());
    if (validation_result != cgltf_result_success) {
        return make_error(ErrorCode::invalid_document,
                          parser_error(validation_result, context));
    }

    return convert_document(*parsed, source_path, context);
}

}  // namespace

ws::core::Result<Model> load_file(std::string_view path, LoadOptions options) {
    try {
        if (path.empty()) {
            return make_error(ErrorCode::invalid_argument,
                              "asset path is empty");
        }
        const std::string filename(path);
        auto bytes = read_file_bytes(filename, options.max_document_bytes);
        if (!bytes) {
            return ws::core::unexpected<ws::core::Error>(bytes.error());
        }
        return load_document(*bytes, filename, options);
    } catch (const std::exception& exception) {
        return make_error(ErrorCode::io_error,
                          std::string("could not load glTF file: ") +
                              exception.what());
    } catch (...) {
        return make_error(ErrorCode::io_error,
                          "could not load glTF file due to an unknown error");
    }
}

ws::core::Result<Model> load_memory(std::span<const std::uint8_t> encoded,
                                    LoadOptions options) {
    try {
        return load_document(encoded, {}, options);
    } catch (const std::exception& exception) {
        return make_error(ErrorCode::parse_failed,
                          std::string("could not load glTF memory: ") +
                              exception.what());
    } catch (...) {
        return make_error(ErrorCode::parse_failed,
                          "could not load glTF memory due to an unknown error");
    }
}

Mat4 multiply(const Mat4& a, const Mat4& b) noexcept {
    Mat4 result;
    result.values.fill(0.0f);
    for (std::size_t column = 0; column < 4; ++column) {
        for (std::size_t row = 0; row < 4; ++row) {
            for (std::size_t k = 0; k < 4; ++k) {
                result.values[column * 4 + row] +=
                    a.values[k * 4 + row] * b.values[column * 4 + k];
            }
        }
    }
    return result;
}

Vec3 transform_point(const Mat4& matrix, Vec3 point) noexcept {
    const auto& m = matrix.values;
    const float x = m[0] * point.x + m[4] * point.y +
                    m[8] * point.z + m[12];
    const float y = m[1] * point.x + m[5] * point.y +
                    m[9] * point.z + m[13];
    const float z = m[2] * point.x + m[6] * point.y +
                    m[10] * point.z + m[14];
    const float w = m[3] * point.x + m[7] * point.y +
                    m[11] * point.z + m[15];
    if (std::isfinite(w) && std::abs(w) > 1.0e-8f &&
        std::abs(w - 1.0f) > 1.0e-8f) {
        return {x / w, y / w, z / w};
    }
    return {x, y, z};
}

Vec3 transform_direction(const Mat4& matrix, Vec3 direction) noexcept {
    const auto& m = matrix.values;
    return {
        m[0] * direction.x + m[4] * direction.y + m[8] * direction.z,
        m[1] * direction.x + m[5] * direction.y + m[9] * direction.z,
        m[2] * direction.x + m[6] * direction.y + m[10] * direction.z,
    };
}

ws::core::Result<std::vector<Mat4>> world_transforms(const Model& model) {
    try {
        const std::size_t count = model.nodes.size();
        if (count > static_cast<std::size_t>(kNoIndex)) {
            return make_error(ErrorCode::resource_limit,
                              "node count exceeds the supported index range");
        }

        std::vector<Mat4> world(count);
        std::vector<std::uint8_t> state(count, 0);
        std::vector<std::uint32_t> path;
        path.reserve(count);

        // Resolve each parent chain iteratively. Besides avoiding call-stack
        // growth for deeply nested scenes, this computes each node exactly
        // once: state 2 is a completed world transform and state 1 marks the
        // current chain, so revisiting it identifies a cycle.
        for (std::size_t start = 0; start < count; ++start) {
            if (state[start] == 2) continue;

            path.clear();
            std::uint32_t current = static_cast<std::uint32_t>(start);
            while (current != kNoIndex) {
                if (current >= count) {
                    return make_error(
                        ErrorCode::invalid_document,
                        "invalid node hierarchy: parent index is outside the node array");
                }
                if (state[current] == 2) break;
                if (state[current] == 1) {
                    return make_error(ErrorCode::invalid_document,
                                      "invalid node hierarchy: cycle detected");
                }

                state[current] = 1;
                path.push_back(current);
                current = model.nodes[current].parent_index;
            }

            while (!path.empty()) {
                const std::uint32_t index = path.back();
                path.pop_back();
                const Node& node = model.nodes[index];

                if (node.parent_index == kNoIndex) {
                    world[index] = node.local_transform;
                } else {
                    // The parent is either the already-completed node that
                    // stopped the upward walk, or the prior item popped from
                    // this path.
                    if (node.parent_index >= count ||
                        state[node.parent_index] != 2) {
                        return make_error(
                            ErrorCode::invalid_document,
                            "invalid node hierarchy: parent transform could not be resolved");
                    }
                    world[index] =
                        multiply(world[node.parent_index], node.local_transform);
                }
                state[index] = 2;
            }
        }
        return world;
    } catch (const std::exception& exception) {
        return make_error(ErrorCode::resource_limit,
                          std::string("could not compute node transforms: ") +
                              exception.what());
    } catch (...) {
        return make_error(ErrorCode::resource_limit,
                          "could not compute node transforms");
    }
}
}  // namespace ws::assets
