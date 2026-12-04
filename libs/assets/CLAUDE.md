# ws::assets - CLAUDE.md

## Responsibility

ws::assets owns renderer-independent import and scene-data structures for
external 3D assets. It does not own GPU resources, rendering, physics,
gameplay, or application policy. The first importer is glTF 2.0 JSON/GLB.

## Dependency rules

- Public headers expose only workspace-owned types.
- cgltf is PRIVATE to src/gltf.cpp; never include it from
  include/ws/assets/ or expose any of its structs/enums.
- ws::image owns raster decoding. ws::assets may retain source image bytes
  and use ws::image::Image, but it does not reimplement image decoding.
- Do not depend on ws::ui, ws::gfx, ws::physics, or any app.
- Apps consume ws::assets through ws:: headers and link targets only.

## API and error handling

- Public functions return ws::core::Result<T> / Status; no exception
  crosses the library boundary.
- File access is local and relative-resource based. Do not add implicit
  network fetches.
- Resource-size limits must be checked before reading external payloads.
- Invalid documents and unsupported required extensions fail explicitly;
  do not quietly produce partially interpreted assets.

## Implementation

- Keep format-specific code in src/ and format-neutral scene values in
  include/ws/assets/.
- Preserve source attributes and transforms; do not bake renderer-specific
  coordinate changes into imported values.
- The importer may retain animation/skin data, but evaluation and GPU upload
  belong to a consumer.
- Add parser fixtures and unit tests for valid data, embedded/external
  resources, malformed data and hierarchy validation.
