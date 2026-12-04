ws_add_library(assets DEPENDS ws::core ws::image)

# cgltf is the file-format parser only. Its header and implementation remain
# private to this wrapper; the public API is entirely ws-owned.
target_link_libraries(ws_assets PRIVATE cgltf::cgltf)

ws_add_test(assets SOURCES tests/test_gltf.cpp)
