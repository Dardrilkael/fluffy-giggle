#include <ws/assets/gltf.hpp>

#include <doctest/doctest.h>

#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

namespace {

constexpr const char* kPositionsAndIndicesBase64 =
    "AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAAAAABAAIA";
constexpr const char* kRedPixelPngBase64 =
    "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGP4z8DwHwAFAAH/iZk9HQAAAABJRU5ErkJggg==";

constexpr std::array<std::uint8_t, 70> kRedPixelPngBytes{
    0x89,0x50,0x4E,0x47,0x0D,0x0A,0x1A,0x0A,0x00,0x00,0x00,0x0D,
    0x49,0x48,0x44,0x52,0x00,0x00,0x00,0x01,0x00,0x00,0x00,0x01,
    0x08,0x06,0x00,0x00,0x00,0x1F,0x15,0xC4,0x89,0x00,0x00,0x00,
    0x0D,0x49,0x44,0x41,0x54,0x78,0x9C,0x63,0xF8,0xCF,0xC0,0xF0,
    0x1F,0x00,0x05,0x00,0x01,0xFF,0x89,0x99,0x3D,0x1D,0x00,0x00,
    0x00,0x00,0x49,0x45,0x4E,0x44,0xAE,0x42,0x60,0x82
};

std::vector<std::uint8_t> bytes(std::string_view value) {
    return {value.begin(), value.end()};
}

std::string embedded_document() {
    return std::string(R"({
      "asset":{"version":"2.0","generator":"ws::assets test"},
      "scene":0,
      "scenes":[{"name":"test-scene","nodes":[0]}],
      "nodes":[
        {"name":"root","translation":[2,0,0],"children":[1]},
        {"name":"mesh-node","translation":[0,3,0],"mesh":0}
      ],
      "meshes":[{"name":"triangle","primitives":[{
        "attributes":{"POSITION":0,"_TEST":1},
        "indices":1,
        "material":0
      }]}],
      "materials":[{
        "name":"red",
        "pbrMetallicRoughness":{
          "baseColorFactor":[0.25,0.5,0.75,1],
          "baseColorTexture":{"index":0}
        }
      }],
      "textures":[{"name":"pixel","source":0}],
      "images":[{
        "name":"pixel",
        "mimeType":"image/png",
        "uri":"data:image/png;base64,)") +
           kRedPixelPngBase64 +
           R"("
      }],
      "buffers":[{
        "byteLength":42,
        "uri":"data:application/octet-stream;base64,)") +
           kPositionsAndIndicesBase64 +
           R"("
      }],
      "bufferViews":[
        {"buffer":0,"byteOffset":0,"byteLength":36},
        {"buffer":0,"byteOffset":36,"byteLength":6}
      ],
      "accessors":[
        {"bufferView":0,"componentType":5126,"count":3,"type":"VEC3",
         "min":[0,0,0],"max":[1,1,0]},
        {"bufferView":1,"componentType":5123,"count":3,"type":"SCALAR"}
      ]
    })";
}

}  // namespace

TEST_CASE("assets: loads an embedded glTF scene, mesh, material and image") {
    const std::vector<std::uint8_t> encoded = bytes(embedded_document());
    auto loaded = ws::assets::load_memory(encoded);
    REQUIRE(loaded.has_value());

    const ws::assets::Model& model = *loaded;
    CHECK(model.version == "2.0");
    CHECK(model.generator == "ws::assets test");
    REQUIRE(model.scenes.size() == 1);
    CHECK(model.scenes[0].name == "test-scene");
    REQUIRE(model.nodes.size() == 2);
    CHECK(model.nodes[0].children.size() == 1);
    CHECK(model.nodes[1].parent_index == 0);

    REQUIRE(model.meshes.size() == 1);
    REQUIRE(model.meshes[0].primitives.size() == 1);
    const auto& primitive = model.meshes[0].primitives[0];
    CHECK(primitive.vertices.size() == 3);
    REQUIRE(primitive.additional_attributes.size() == 1);
    CHECK(primitive.additional_attributes[0].name == "_TEST");
    CHECK(primitive.additional_attributes[0].components == 1);
    CHECK(primitive.additional_attributes[0].values.size() == 3);
    CHECK(primitive.indices == std::vector<std::uint32_t>{0, 1, 2});
    CHECK(primitive.material_index == 0);
    CHECK(primitive.bounds.valid);
    CHECK(primitive.bounds.max.x == doctest::Approx(1.0f));
    CHECK(primitive.bounds.max.y == doctest::Approx(1.0f));

    REQUIRE(model.materials.size() == 1);
    CHECK(model.materials[0].base_color_factor.x ==
          doctest::Approx(0.25f));
    CHECK(model.materials[0].base_color_texture.texture_index == 0);
    REQUIRE(model.textures.size() == 1);
    CHECK(model.textures[0].image_index == 0);

    REQUIRE(model.images.size() == 1);
    CHECK(model.images[0].encoded_bytes.size() == 70);
    CHECK(model.images[0].decoded.valid());
    CHECK(model.images[0].decoded.width == 1);
    CHECK(model.images[0].decoded.height == 1);
    CHECK(model.images[0].decoded.channels == 4);

    auto transforms = ws::assets::world_transforms(model);
    REQUIRE(transforms.has_value());
    const auto world_position =
        ws::assets::transform_point((*transforms)[1], {0.0f, 0.0f, 0.0f});
    CHECK(world_position.x == doctest::Approx(2.0f));
    CHECK(world_position.y == doctest::Approx(3.0f));
    CHECK(world_position.z == doctest::Approx(0.0f));
}

TEST_CASE("assets: loads a binary GLB document with its embedded buffer") {
    std::string json = embedded_document();
    const std::string uri =
        std::string("data:application/octet-stream;base64,") +
        kPositionsAndIndicesBase64;
    const std::size_t uri_value = json.find(uri);
    REQUIRE(uri_value != std::string::npos);
    const std::size_t uri_key = json.rfind("\"uri\":", uri_value);
    REQUIRE(uri_key != std::string::npos);
    const std::size_t comma = json.rfind(',', uri_key);
    REQUIRE(comma != std::string::npos);
    const std::size_t uri_end = json.find('"', uri_value + uri.size());
    REQUIRE(uri_end != std::string::npos);
    json.erase(comma, uri_end - comma + 1);

    const std::string image_uri =
        std::string("data:image/png;base64,") + kRedPixelPngBase64;
    const std::size_t image_value = json.find(image_uri);
    REQUIRE(image_value != std::string::npos);
    const std::size_t image_key = json.rfind("\"uri\":", image_value);
    REQUIRE(image_key != std::string::npos);
    const std::size_t image_end =
        json.find('"', image_value + image_uri.size());
    REQUIRE(image_end != std::string::npos);
    json.replace(image_key, image_end - image_key + 1, "\"bufferView\":2");

    const std::string buffer_length = "\"byteLength\":42";
    const std::size_t length_pos = json.find(buffer_length);
    REQUIRE(length_pos != std::string::npos);
    json.replace(length_pos, buffer_length.size(), "\"byteLength\":112");

    const std::size_t accessors_pos = json.find("\"accessors\"");
    REQUIRE(accessors_pos != std::string::npos);
    const std::size_t views_end = json.rfind(']', accessors_pos);
    REQUIRE(views_end != std::string::npos);
    json.insert(views_end,
                ",{\"buffer\":0,\"byteOffset\":42,\"byteLength\":70}");

    while ((json.size() & 3u) != 0u) json.push_back(' ');

    const std::array<std::uint8_t, 42> mesh_binary{
        0,0,0,0, 0,0,0,0, 0,0,0,0,
        0,0,128,63, 0,0,0,0, 0,0,0,0,
        0,0,0,0, 0,0,128,63, 0,0,0,0,
        0,0, 1,0, 2,0
    };
    std::vector<std::uint8_t> binary(mesh_binary.begin(), mesh_binary.end());
    binary.insert(binary.end(), kRedPixelPngBytes.begin(),
                  kRedPixelPngBytes.end());
    std::vector<std::uint8_t> glb;
    const auto append_u32 = [&glb](std::uint32_t value) {
        glb.push_back(static_cast<std::uint8_t>(value & 0xFFu));
        glb.push_back(static_cast<std::uint8_t>((value >> 8) & 0xFFu));
        glb.push_back(static_cast<std::uint8_t>((value >> 16) & 0xFFu));
        glb.push_back(static_cast<std::uint8_t>((value >> 24) & 0xFFu));
    };
    const std::size_t bin_length = (binary.size() + 3u) & ~std::size_t{3u};
    const std::uint32_t total_length = static_cast<std::uint32_t>(
        12u + 8u + json.size() + 8u + bin_length);
    append_u32(0x46546C67u);  // "glTF"
    append_u32(2u);
    append_u32(total_length);
    append_u32(static_cast<std::uint32_t>(json.size()));
    append_u32(0x4E4F534Au);  // "JSON"
    glb.insert(glb.end(), json.begin(), json.end());
    append_u32(static_cast<std::uint32_t>(bin_length));
    append_u32(0x004E4942u);  // "BIN\0"
    glb.insert(glb.end(), binary.begin(), binary.end());
    glb.resize(glb.size() + (bin_length - binary.size()), 0u);

    const auto loaded = ws::assets::load_memory(glb);
    REQUIRE(loaded.has_value());
    REQUIRE(loaded->meshes.size() == 1);
    REQUIRE(loaded->meshes[0].primitives.size() == 1);
    CHECK(loaded->meshes[0].primitives[0].vertices.size() == 3);
    CHECK(loaded->meshes[0].primitives[0].indices.size() == 3);
}

TEST_CASE("assets: resolves external glTF buffers and images from the asset folder") {
    const std::filesystem::path folder =
        std::filesystem::temp_directory_path() / "ws_assets_gltf_external_test";
    std::error_code ignored;
    std::filesystem::remove_all(folder, ignored);
    std::filesystem::create_directories(folder);

    const std::array<std::uint8_t, 42> binary{
        0,0,0,0, 0,0,0,0, 0,0,0,0,
        0,0,128,63, 0,0,0,0, 0,0,0,0,
        0,0,0,0, 0,0,128,63, 0,0,0,0,
        0,0, 1,0, 2,0
    };
    {
        std::ofstream file(folder / "mesh.bin", std::ios::binary);
        file.write(reinterpret_cast<const char*>(binary.data()),
                   static_cast<std::streamsize>(binary.size()));
    }
    {
        std::ofstream file(folder / "pixel.png", std::ios::binary);
        file.write(reinterpret_cast<const char*>(kRedPixelPngBytes.data()),
                   static_cast<std::streamsize>(kRedPixelPngBytes.size()));
    }
    std::string document = embedded_document();
    const std::string data_buffer =
        std::string("data:application/octet-stream;base64,") +
        kPositionsAndIndicesBase64;
    const std::string external_buffer = "mesh.bin";
    const auto buffer_pos = document.find(data_buffer);
    REQUIRE(buffer_pos != std::string::npos);
    document.replace(buffer_pos, data_buffer.size(), external_buffer);
    const std::string image_data =
        std::string("data:image/png;base64,") + kRedPixelPngBase64;
    const auto image_pos = document.find(image_data);
    REQUIRE(image_pos != std::string::npos);
    document.replace(image_pos, image_data.size(), "pixel.png");
    {
        std::ofstream file(folder / "scene.gltf", std::ios::binary);
        file.write(document.data(),
                   static_cast<std::streamsize>(document.size()));
    }

    const std::string scene_path = (folder / "scene.gltf").string();
    const auto loaded = ws::assets::load_file(scene_path);
    CHECK(loaded.has_value());
    if (loaded) {
        REQUIRE(loaded->meshes.size() == 1);
        CHECK(loaded->meshes[0].primitives[0].vertices.size() == 3);
        CHECK(loaded->images.size() == 1);
        CHECK(loaded->images[0].decoded.valid());
    }

    // A declared buffer size may never be trusted until the referenced file
    // is confirmed large enough; a short file must fail before accessor reads.
    {
        std::ofstream file(folder / "mesh.bin", std::ios::binary | std::ios::trunc);
        file.write(reinterpret_cast<const char*>(binary.data()),
                   static_cast<std::streamsize>(binary.size() - 1));
    }
    CHECK_FALSE(ws::assets::load_file(scene_path).has_value());
    std::filesystem::remove_all(folder, ignored);
}

TEST_CASE("assets: rejects malformed documents and invalid node hierarchies") {
    const std::vector<std::uint8_t> malformed =
        bytes("{ this is not glTF JSON");
    CHECK_FALSE(ws::assets::load_memory(malformed).has_value());

    ws::assets::Model cyclic;
    cyclic.nodes.resize(2);
    cyclic.nodes[0].parent_index = 1;
    cyclic.nodes[1].parent_index = 0;
    CHECK_FALSE(ws::assets::world_transforms(cyclic).has_value());

    ws::assets::Model bad_parent;
    bad_parent.nodes.resize(1);
    bad_parent.nodes[0].parent_index = 4;
    CHECK_FALSE(ws::assets::world_transforms(bad_parent).has_value());
}

TEST_CASE("assets: resolves very deep node hierarchies without recursion") {
    constexpr std::size_t node_count = 65536;
    ws::assets::Model model;
    model.nodes.resize(node_count);
    for (std::size_t i = 0; i < node_count; ++i) {
        auto& node = model.nodes[i];
        node.parent_index =
            i + 1 < node_count
                ? static_cast<std::uint32_t>(i + 1)
                : ws::assets::kNoIndex;
        node.local_transform.values[12] = 1.0f;
    }

    const auto transforms = ws::assets::world_transforms(model);
    REQUIRE(transforms.has_value());
    CHECK((*transforms)[node_count - 1].values[12] == doctest::Approx(1.0f));
    CHECK((*transforms)[0].values[12] ==
          doctest::Approx(static_cast<float>(node_count)));
}

TEST_CASE("assets: applies resource limits to embedded buffers and data images") {
    const std::vector<std::uint8_t> encoded = bytes(embedded_document());

    ws::assets::LoadOptions per_resource;
    per_resource.max_resource_bytes = 41;
    CHECK_FALSE(ws::assets::load_memory(encoded, per_resource).has_value());

    ws::assets::LoadOptions image_limit;
    image_limit.max_image_bytes = 69;
    CHECK_FALSE(ws::assets::load_memory(encoded, image_limit).has_value());

    ws::assets::LoadOptions aggregate;
    aggregate.max_total_resource_bytes = 100;
    CHECK_FALSE(ws::assets::load_memory(encoded, aggregate).has_value());
}

TEST_CASE("assets: rejects malformed and non-canonical base64 image data URIs") {
    const auto rejects_image_payload = [](std::string_view payload) {
        std::string document = embedded_document();
        const std::string prefix = "data:image/png;base64,";
        const std::size_t data_begin = document.find(prefix);
        REQUIRE(data_begin != std::string::npos);
        const std::size_t payload_begin = data_begin + prefix.size();
        const std::size_t payload_end = document.find('"', payload_begin);
        REQUIRE(payload_end != std::string::npos);
        document.replace(payload_begin, payload_end - payload_begin, payload);
        const auto encoded = bytes(document);
        CHECK_FALSE(ws::assets::load_memory(encoded).has_value());
    };

    rejects_image_payload("AA===");

    // The changed low four bits are padding bits: a permissive decoder emits
    // the exact original PNG, while a strict base64 decoder must reject it.
    std::string non_canonical_png = kRedPixelPngBase64;
    REQUIRE(non_canonical_png.ends_with("gg=="));
    non_canonical_png.replace(non_canonical_png.size() - 4, 4, "gh==");
    rejects_image_payload(non_canonical_png);
}
