add_library(ws_world INTERFACE)
add_library(ws::world ALIAS ws_world)
target_include_directories(ws_world
  INTERFACE "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>")
target_compile_features(ws_world INTERFACE cxx_std_20)
target_link_libraries(ws_world INTERFACE ws::core)

ws_add_test(world SOURCES
  tests/test_coords.cpp
  tests/test_chunk_state.cpp
  tests/test_chunk_directory.cpp
  tests/test_chunk_lifecycle.cpp
  tests/test_chunked_grid3d.cpp
  LINK ws::world)