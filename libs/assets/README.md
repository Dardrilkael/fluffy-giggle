# ws::assets

ws::assets imports 3D scene assets into a renderer-independent C++ model.
The first supported interchange format is glTF 2.0 (.gltf JSON and .glb
binary).

## Public boundary

- The public API uses workspace-owned structures and ws::core::Result.
- cgltf is a private parser dependency, used only by src/gltf.cpp.
- ws::image is used to decode image payloads; encoded image bytes are also
  retained for renderers that need to upload them directly.
- No Vulkan, ws::ui, GPU handle, file dialog, or app type appears in this
  library. A renderer or editor converts the scene model to its own resources.

## Load a model

    #include <ws/assets/gltf.hpp>

    auto loaded = ws::assets::load_file("models/scene.glb");
    if (!loaded) {
        // loaded.error().message
        return;
    }

    const ws::assets::Model& model = *loaded;
    auto node_matrices = ws::assets::world_transforms(model);
    if (!node_matrices) {
        // Invalid hierarchy.
        return;
    }

load_memory accepts a complete .gltf or .glb document when its buffers
and images are embedded as GLB buffer data or base64 data URIs. Use
load_file when the document references relative external buffers or images.
Remote HTTP(S) resources are intentionally not fetched.

## Model data

The model retains scenes and node hierarchy/transforms, mesh primitives,
decoded vertex/index data, additional vertex attributes, morph targets,
material factors and texture references, texture samplers and images,
skins/inverse-bind matrices, cameras, punctual lights and animation
samplers/channels. Accessor values are expanded into floating-point arrays;
normalized integer attributes are represented by their normalized values.
Matrices use glTF's column-major layout.

The library imports animation tracks but does not evaluate them. Skinning,
morph evaluation, retargeting, GPU upload and rendering belong to consumers.

Unknown required extensions are rejected instead of silently loading an
incomplete scene. The initial importer supports core glTF 2.0 plus
KHR_materials_unlit, KHR_texture_transform, KHR_mesh_quantization and
KHR_lights_punctual. Compressed mesh extensions such as Draco and
meshopt currently return an explicit unsupported-feature error. Sparse
floating-point attributes are unpacked by the parser; sparse index accessors
are reported as unsupported by the current index path.

## Resource limits

LoadOptions bounds the document, each buffer resource, each image, and the
aggregate resource payload. Limits apply consistently to external files,
data-URI resources and GLB binary chunks. The defaults are intended for
desktop assets and can be lowered for constrained hosts.
decode_images=false keeps encoded image bytes but skips the ws::image
decode step.

## Viewer

apps/asset_viewer is an independent desktop consumer. It previews static
triangle meshes and base-color textures through ws::ui; it is not part of
voxel_game. The viewer is intentionally smaller than the importer: it does
not yet evaluate skins/morphs/animation or implement the full metallic-
roughness/normal/occlusion/emissive shading pipeline.
