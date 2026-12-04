#include <ws/assets/gltf.hpp>
#include <ws/core/log.hpp>
#include <ws/ui/app.hpp>
#include <ws/input/event.hpp>
#include <ws/ui/renderer2d.hpp>
#include <ws/ui/renderer3d.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace {

using ws::assets::Vec3;

[[nodiscard]] Vec3 add(Vec3 a, Vec3 b) {
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}

[[nodiscard]] Vec3 subtract(Vec3 a, Vec3 b) {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}

[[nodiscard]] Vec3 multiply(Vec3 value, float scalar) {
    return {value.x * scalar, value.y * scalar, value.z * scalar};
}

[[nodiscard]] Vec3 cross(Vec3 a, Vec3 b) {
    return {a.y * b.z - a.z * b.y,
            a.z * b.x - a.x * b.z,
            a.x * b.y - a.y * b.x};
}

[[nodiscard]] Vec3 normalize(Vec3 value) {
    const float length_squared =
        value.x * value.x + value.y * value.y + value.z * value.z;
    if (length_squared <= 1.0e-20f) return {0.0f, 1.0f, 0.0f};
    const float inverse = 1.0f / std::sqrt(length_squared);
    return multiply(value, inverse);
}

[[nodiscard]] Vec3 transform_normal(const ws::assets::Mat4& matrix,
                                    Vec3 normal) {
    const auto& m = matrix.values;
    const Vec3 c0{m[0], m[1], m[2]};
    const Vec3 c1{m[4], m[5], m[6]};
    const Vec3 c2{m[8], m[9], m[10]};
    const float determinant =
        c0.x * (c1.y * c2.z - c1.z * c2.y) -
        c1.x * (c0.y * c2.z - c0.z * c2.y) +
        c2.x * (c0.y * c1.z - c0.z * c1.y);
    if (std::abs(determinant) <= 1.0e-10f) {
        return normalize(ws::assets::transform_direction(matrix, normal));
    }
    const Vec3 n0 = cross(c1, c2);
    const Vec3 n1 = cross(c2, c0);
    const Vec3 n2 = cross(c0, c1);
    const Vec3 transformed = multiply(
        add(add(multiply(n0, normal.x), multiply(n1, normal.y)),
            multiply(n2, normal.z)),
        1.0f / determinant);
    return normalize(transformed);
}

[[nodiscard]] float linear_determinant(const ws::assets::Mat4& matrix) {
    const auto& m = matrix.values;
    return m[0] * (m[5] * m[10] - m[9] * m[6]) -
           m[4] * (m[1] * m[10] - m[9] * m[2]) +
           m[8] * (m[1] * m[6] - m[5] * m[2]);
}

[[nodiscard]] std::vector<std::uint32_t> make_triangles(
    const ws::assets::Primitive& primitive) {
    const auto& indices = primitive.indices;
    std::vector<std::uint32_t> triangles;
    switch (primitive.mode) {
        case ws::assets::PrimitiveMode::triangles:
            triangles.assign(indices.begin(),
                             indices.begin() + (indices.size() / 3) * 3);
            break;
        case ws::assets::PrimitiveMode::triangle_strip:
            if (indices.size() >= 3) {
                triangles.reserve((indices.size() - 2) * 3);
                for (std::size_t i = 2; i < indices.size(); ++i) {
                    if ((i & 1u) == 0u) {
                        triangles.push_back(indices[i - 2]);
                        triangles.push_back(indices[i - 1]);
                    } else {
                        triangles.push_back(indices[i - 1]);
                        triangles.push_back(indices[i - 2]);
                    }
                    triangles.push_back(indices[i]);
                }
            }
            break;
        case ws::assets::PrimitiveMode::triangle_fan:
            if (indices.size() >= 3) {
                triangles.reserve((indices.size() - 2) * 3);
                for (std::size_t i = 2; i < indices.size(); ++i) {
                    triangles.push_back(indices[0]);
                    triangles.push_back(indices[i - 1]);
                    triangles.push_back(indices[i]);
                }
            }
            break;
        case ws::assets::PrimitiveMode::points:
        case ws::assets::PrimitiveMode::lines:
        case ws::assets::PrimitiveMode::line_loop:
        case ws::assets::PrimitiveMode::line_strip:
        default:
            break;
    }
    return triangles;
}

void generate_missing_normals(ws::ui::r3d::MeshData& mesh) {
    std::vector<Vec3> accumulated(mesh.vertices.size());
    for (std::size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
        const auto a = mesh.indices[i];
        const auto b = mesh.indices[i + 1];
        const auto c = mesh.indices[i + 2];
        const Vec3 pa{mesh.vertices[a].pos[0], mesh.vertices[a].pos[1],
                      mesh.vertices[a].pos[2]};
        const Vec3 pb{mesh.vertices[b].pos[0], mesh.vertices[b].pos[1],
                      mesh.vertices[b].pos[2]};
        const Vec3 pc{mesh.vertices[c].pos[0], mesh.vertices[c].pos[1],
                      mesh.vertices[c].pos[2]};
        const Vec3 face = cross(subtract(pb, pa), subtract(pc, pa));
        accumulated[a] = add(accumulated[a], face);
        accumulated[b] = add(accumulated[b], face);
        accumulated[c] = add(accumulated[c], face);
    }
    for (std::size_t i = 0; i < mesh.vertices.size(); ++i) {
        const Vec3 normal = normalize(accumulated[i]);
        mesh.vertices[i].normal[0] = normal.x;
        mesh.vertices[i].normal[1] = normal.y;
        mesh.vertices[i].normal[2] = normal.z;
    }
}

[[nodiscard]] std::uint8_t factor_byte(float value) {
    const float bounded = std::clamp(value, 0.0f, 1.0f);
    return static_cast<std::uint8_t>(std::lround(bounded * 255.0f));
}

struct PendingDraw {
    ws::ui::r3d::MeshData geometry;
    ws::ui::r3d::MeshMaterial material;
};

class AssetViewerApp final : public ws::ui::App {
public:
    AssetViewerApp(ws::ui::AppConfig config, std::string path)
        : ws::ui::App(std::move(config)), path_(std::move(path)) {}

protected:
    void on_event(ws::input::Event& event) override {
        ws::input::EventDispatcher dispatcher{event};
        dispatcher.dispatch<ws::input::KeyPressedEvent>(
            [this](const ws::input::KeyPressedEvent& key) {
                if (!key.repeat && key.keycode == 256) {
                    request_stop();
                    return true;
                }
                return false;
            });
    }

    void on_setup() override {
        font_ = ws::ui::r2d::load_default_font(16.0f);
        load_asset();
    }

    void on_update() override {
        namespace r2d = ws::ui::r2d;
        namespace r3d = ws::ui::r3d;

        const r2d::FrameSize frame = r2d::frame_size();
        r2d::begin();
        r2d::set_layer(0);
        r2d::draw_quad(0.0f, 0.0f, frame.width, frame.height,
                       r2d::rgba(19, 25, 32));
        r2d::end();

        const auto now = std::chrono::steady_clock::now();
        const float elapsed =
            std::chrono::duration<float>(now - start_time_).count();
        r2d::Camera3D camera;
        camera.eye[0] = std::sin(elapsed * 0.22f) * 3.4f;
        camera.eye[1] = 0.45f;
        camera.eye[2] = std::cos(elapsed * 0.22f) * 3.4f;
        camera.target[0] = 0.0f;
        camera.target[1] = 0.0f;
        camera.target[2] = 0.0f;
        camera.up[0] = 0.0f;
        camera.up[1] = 1.0f;
        camera.up[2] = 0.0f;
        camera.fov_y = 0.785398163f;
        camera.near_z = 0.05f;
        camera.far_z = 100.0f;

        r2d::begin(camera);
        r3d::Light3D light;
        light.dir[0] = -0.35f;
        light.dir[1] = 0.82f;
        light.dir[2] = 0.45f;
        light.ambient = 0.38f;
        (void)r3d::set_light(light);

        r3d::Transform3D transform;
        transform.yaw = elapsed * 0.12f;
        for (const DrawItem& item : draws_) {
            r3d::draw_mesh(item.mesh, transform, item.material);
        }
        r2d::end();

        r2d::begin();
        r2d::set_layer(10);
        if (!font_.empty()) {
            (void)r2d::draw_text(18.0f, 16.0f, "WS 3D ASSET VIEWER",
                                 font_, r2d::rgba(238, 242, 247));
            (void)r2d::draw_text(18.0f, 40.0f, path_.c_str(),
                                 font_, r2d::rgba(170, 184, 197));
            (void)r2d::draw_text(
                18.0f, frame.height - 42.0f, status_.c_str(),
                font_, r2d::rgba(187, 202, 186));
            (void)r2d::draw_text(
                18.0f, frame.height - 21.0f,
                "glTF 2.0 / GLB  |  auto-orbit preview  |  Esc exits",
                font_, r2d::rgba(139, 154, 168));
        }
        r2d::end();
    }

private:
    struct DrawItem {
        ws::ui::r3d::Mesh mesh{};
        ws::ui::r3d::MeshMaterial material{};
    };

    void load_asset() {
        namespace r2d = ws::ui::r2d;
        namespace r3d = ws::ui::r3d;
        auto loaded = ws::assets::load_file(path_);
        if (!loaded) {
            status_ = "Load failed: " + loaded.error().message;
            ws::core::error("asset_viewer: {}", status_);
            return;
        }
        const ws::assets::Model& model = *loaded;

        std::vector<r2d::Texture> textures(model.images.size());
        for (std::size_t i = 0; i < model.images.size(); ++i) {
            const auto& image = model.images[i];
            if (!image.encoded_bytes.empty()) {
                textures[i] = r2d::load_texture_from_memory(
                    image.encoded_bytes.data(), image.encoded_bytes.size());
            }
        }

        auto worlds = ws::assets::world_transforms(model);
        if (!worlds) {
            status_ = "Invalid node hierarchy: " + worlds.error().message;
            return;
        }

        std::vector<bool> active(model.nodes.size(), false);
        std::vector<std::uint32_t> scene_nodes;
        if (model.default_scene < model.scenes.size()) {
            const auto& roots = model.scenes[model.default_scene].root_nodes;
            scene_nodes.insert(scene_nodes.end(), roots.begin(), roots.end());
        } else {
            for (std::size_t i = 0; i < model.nodes.size(); ++i) {
                if (model.nodes[i].parent_index == ws::assets::kNoIndex) {
                    scene_nodes.push_back(static_cast<std::uint32_t>(i));
                }
            }
        }

        // Scene graphs can be arbitrarily deep. Keep the viewer's visibility
        // walk iterative too, rather than recursing once per hierarchy level.
        while (!scene_nodes.empty()) {
            const std::uint32_t index = scene_nodes.back();
            scene_nodes.pop_back();
            if (index >= model.nodes.size() || active[index]) continue;
            active[index] = true;
            const auto& children = model.nodes[index].children;
            scene_nodes.insert(scene_nodes.end(), children.begin(),
                               children.end());
        }

        std::vector<PendingDraw> pending;
        Vec3 bounds_min{std::numeric_limits<float>::max(),
                        std::numeric_limits<float>::max(),
                        std::numeric_limits<float>::max()};
        Vec3 bounds_max{std::numeric_limits<float>::lowest(),
                        std::numeric_limits<float>::lowest(),
                        std::numeric_limits<float>::lowest()};

        for (std::size_t node_index = 0; node_index < model.nodes.size();
             ++node_index) {
            if (!active[node_index]) continue;
            const auto& node = model.nodes[node_index];
            if (node.mesh_index >= model.meshes.size()) continue;
            const auto& mesh = model.meshes[node.mesh_index];
            const auto& world = (*worlds)[node_index];
            const bool mirrored = linear_determinant(world) < 0.0f;

            for (const auto& primitive : mesh.primitives) {
                std::vector<std::uint32_t> triangles =
                    make_triangles(primitive);
                if (triangles.empty() || primitive.vertices.empty()) continue;

                PendingDraw draw;
                draw.geometry.vertices.resize(primitive.vertices.size());
                draw.geometry.indices = std::move(triangles);
                if (mirrored) {
                    for (std::size_t i = 0; i + 2 < draw.geometry.indices.size();
                         i += 3) {
                        std::swap(draw.geometry.indices[i + 1],
                                  draw.geometry.indices[i + 2]);
                    }
                }

                bool has_normals = true;
                for (std::size_t i = 0; i < primitive.vertices.size(); ++i) {
                    const auto& source = primitive.vertices[i];
                    auto& target = draw.geometry.vertices[i];
                    const Vec3 position =
                        ws::assets::transform_point(world, source.position);
                    target.pos[0] = position.x;
                    target.pos[1] = position.y;
                    target.pos[2] = position.z;
                    bounds_min.x = std::min(bounds_min.x, position.x);
                    bounds_min.y = std::min(bounds_min.y, position.y);
                    bounds_min.z = std::min(bounds_min.z, position.z);
                    bounds_max.x = std::max(bounds_max.x, position.x);
                    bounds_max.y = std::max(bounds_max.y, position.y);
                    bounds_max.z = std::max(bounds_max.z, position.z);

                    if (source.has_normal) {
                        const Vec3 normal =
                            transform_normal(world, source.normal);
                        target.normal[0] = normal.x;
                        target.normal[1] = normal.y;
                        target.normal[2] = normal.z;
                    } else {
                        has_normals = false;
                    }
                    target.uv[0] = source.texcoord0.x;
                    target.uv[1] = source.texcoord0.y;
                }

                if (!has_normals) generate_missing_normals(draw.geometry);

                const ws::assets::Material* source_material = nullptr;
                if (primitive.material_index < model.materials.size()) {
                    source_material =
                        &model.materials[primitive.material_index];
                }
                if (source_material != nullptr) {
                    const auto& factor = source_material->base_color_factor;
                    draw.material.tint = r2d::rgba(
                        factor_byte(factor.x), factor_byte(factor.y),
                        factor_byte(factor.z), factor_byte(factor.w));
                    if (source_material->alpha_mode !=
                        ws::assets::AlphaMode::opaque) {
                        // Alpha-mask and blend materials both contain
                        // transparent texels. Do not let those texels write
                        // depth and occlude opaque surfaces behind them.
                        draw.material.depth_write = false;
                    }
                    if (source_material->base_color_texture.texcoord == 0 &&
                        source_material->base_color_texture.texture_index <
                            model.textures.size()) {
                        const auto image_index =
                            model.textures[source_material->base_color_texture
                                               .texture_index]
                                .image_index;
                        if (image_index < textures.size()) {
                            draw.material.texture = textures[image_index];
                        }
                    }
                    if (source_material->double_sided) {
                        make_double_sided(draw.geometry);
                    }
                }
                pending.push_back(std::move(draw));
            }
        }

        if (pending.empty()) {
            status_ = "Asset loaded, but the selected scene has no triangle meshes.";
            return;
        }

        const Vec3 center = multiply(add(bounds_min, bounds_max), 0.5f);
        const Vec3 extent = subtract(bounds_max, bounds_min);
        const float largest = std::max({extent.x, extent.y, extent.z});
        const float fit_scale =
            largest > 1.0e-6f ? 2.0f / largest : 1.0f;

        for (PendingDraw& source : pending) {
            for (auto& vertex : source.geometry.vertices) {
                vertex.pos[0] = (vertex.pos[0] - center.x) * fit_scale;
                vertex.pos[1] = (vertex.pos[1] - center.y) * fit_scale;
                vertex.pos[2] = (vertex.pos[2] - center.z) * fit_scale;
            }
            const auto created = r3d::create_mesh(source.geometry);
            if (!created) {
                ws::core::warn("asset_viewer: mesh upload failed: {}",
                               created.error().message);
                continue;
            }
            draws_.push_back(DrawItem{*created, source.material});
        }

        status_ = "Loaded " + std::to_string(draws_.size()) +
                  " renderable primitives | " +
                  std::to_string(model.materials.size()) + " materials | " +
                  std::to_string(model.images.size()) + " images";
        if (draws_.empty()) status_ = "Asset parsed, but GPU mesh creation failed.";
        ws::core::info("asset_viewer: {}", status_);
    }

    void make_double_sided(ws::ui::r3d::MeshData& geometry) {
        const std::size_t original_count = geometry.vertices.size();
        const std::size_t index_count = geometry.indices.size();
        if (original_count > std::numeric_limits<std::uint32_t>::max() / 2u) {
            return;
        }
        geometry.vertices.reserve(original_count * 2u);
        geometry.indices.reserve(index_count * 2u);
        for (std::size_t i = 0; i + 2 < index_count; i += 3) {
            const std::uint32_t a = geometry.indices[i];
            const std::uint32_t b = geometry.indices[i + 1];
            const std::uint32_t c = geometry.indices[i + 2];
            const std::uint32_t base =
                static_cast<std::uint32_t>(geometry.vertices.size());
            const std::uint32_t source_indices[3] = {a, c, b};
            for (const std::uint32_t source_index : source_indices) {
                auto vertex = geometry.vertices[source_index];
                vertex.normal[0] = -vertex.normal[0];
                vertex.normal[1] = -vertex.normal[1];
                vertex.normal[2] = -vertex.normal[2];
                geometry.vertices.push_back(vertex);
            }
            geometry.indices.push_back(base);
            geometry.indices.push_back(base + 1u);
            geometry.indices.push_back(base + 2u);
        }
    }

    std::string path_;
    std::string status_ = "Loading asset...";
    r2d::Font font_{};
    std::vector<DrawItem> draws_;
    std::chrono::steady_clock::time_point start_time_ =
        std::chrono::steady_clock::now();
};

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2 || argv == nullptr || argv[1] == nullptr) {
        std::fprintf(stderr,
                     "Usage: asset_viewer <model.gltf|model.glb>\n");
        return 2;
    }

    ws::ui::AppConfig config;
    config.title = "WS 3D Asset Viewer";
    config.width = 1280;
    config.height = 800;
    AssetViewerApp app{std::move(config), argv[1]};
    return app.run();
}
