# apps/voxel_game - the first-person voxel sandbox on the ws stack:
# ws::ui renders chunk meshes, ws::physics3d drives player collision,
# ws::audio synthesizes place/break one-shots, and ws::rgba_terrain_core
# supplies the generic RGBA voxel format. The app-owned terrain adapter
# translates generic voxel IDs into this game's block and biome vocabulary.
find_package(Threads REQUIRED)
find_package(Python3 COMPONENTS Interpreter REQUIRED)
file(GLOB VOXEL_STRING_RESOURCES CONFIGURE_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/res/values*/strings.xml")
set(VOXEL_STRING_HEADER "${CMAKE_CURRENT_BINARY_DIR}/generated/voxel_strings.hpp")
add_custom_command(
  OUTPUT "${VOXEL_STRING_HEADER}"
  COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/generate_voxel_strings.py"
          --resources "${CMAKE_CURRENT_SOURCE_DIR}/res"
          --output "${VOXEL_STRING_HEADER}"
  DEPENDS "${CMAKE_SOURCE_DIR}/tools/generate_voxel_strings.py"
          ${VOXEL_STRING_RESOURCES}
  COMMENT "Generating voxel UI strings"
  VERBATIM)
add_custom_target(voxel_strings DEPENDS "${VOXEL_STRING_HEADER}")
add_test(NAME voxel_string_resources
  COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/test_generate_voxel_strings.py")
function(voxel_use_strings target)
  add_dependencies(${target} voxel_strings)
  target_include_directories(${target} PRIVATE
    "${CMAKE_CURRENT_BINARY_DIR}/generated")
endfunction()

ws_add_app(voxel_game DEPENDS ws::ui ws::physics ws::audio ws::gameplay ws::world ws::jobs ws::settings ws::platform ws::rgba_terrain_core ws::image)
target_sources(voxel_game PRIVATE
  src/terrain_import.cpp src/terrain_world_io.cpp src/production_terrain.cpp
  src/production_spawn.cpp src/gameplay_session.cpp src/screens.cpp
  src/menus.cpp src/hud.cpp src/world_loader.cpp src/audio_bridge.cpp
  src/localized_font.cpp
  src/persistence/chunk_codec.cpp src/persistence/region_store.cpp
  src/persistence/saved_chunk_source.cpp src/persistence/session_snapshot.cpp
  src/persistence/world_manifest.cpp src/persistence/world_browser.cpp
  src/persistence/chunk_saver.cpp)
target_link_libraries(voxel_game PRIVATE Threads::Threads)
target_include_directories(voxel_game PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
voxel_use_strings(voxel_game)



# T8.5: generated UTF-8 resources, runtime lookup/formatting and item names.
ws_add_test(voxel_localization
  SOURCES src/localized_font.cpp tests/test_localization.cpp
  LINK ws::ui
  DEPENDS ws::gameplay)
if(TARGET test_voxel_localization)
  target_include_directories(test_voxel_localization PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
  voxel_use_strings(test_voxel_localization)
endif()

# The headless session suite (T1.3): the gameplay session driven by
# scripted intents - walk, jump, mine, place, craft - with no window or
# GPU. Same shape as the logic suite: world.cpp + the session's own TU.
ws_add_test(voxel_session
  SOURCES src/world.cpp src/gameplay_session.cpp src/menus.cpp src/hud.cpp
          tests/test_voxel_session.cpp
  LINK ws::ui
  DEPENDS ws::physics ws::audio ws::gameplay ws::world ws::jobs)
if(TARGET test_voxel_session)
  target_include_directories(test_voxel_session PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_SOURCE_DIR}/libs/physics/include")
  target_link_libraries(test_voxel_session PRIVATE Threads::Threads)
  voxel_use_strings(test_voxel_session)
endif()

# The headless logic suite: worldgen determinism, independent frustum
# oracles, DDA raycasts, direct-grid movement, deterministic player replay,
# and menu/settings geometry. A separate terrain-import suite checks the
# RGBA-to-game adapter, preflight rejection and chunk-coordinate mapping. LINK
# names the default-link override (ws::ui - the suite's TUs include
# world.cpp, which includes ws/ui headers), and DEPENDS carries the rest
# (ws_add_test's LINK is SINGLE-value).
ws_add_test(voxel_logic
  SOURCES src/world.cpp src/renderer.cpp tests/test_voxel_logic.cpp
          tests/test_world_directory.cpp
  LINK ws::ui
  DEPENDS ws::physics ws::audio ws::gameplay ws::world ws::jobs)
if(TARGET test_voxel_logic)
  # The suite uses the public VoxelGrid3D API; add the physics include
  # path explicitly because LINK is link-only for non-library consumers.
  target_include_directories(test_voxel_logic PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_SOURCE_DIR}/libs/physics/include")
  target_link_libraries(test_voxel_logic PRIVATE Threads::Threads)
endif()

ws_add_test(voxel_block_defs
  SOURCES src/world.cpp tests/test_block_defs.cpp
  LINK ws::ui
  DEPENDS ws::physics ws::gameplay ws::world ws::jobs)
if(TARGET test_voxel_block_defs)
  target_include_directories(test_voxel_block_defs PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_SOURCE_DIR}/libs/physics/include")
endif()

ws_add_test(voxel_mining
  SOURCES src/world.cpp tests/test_mining.cpp
  LINK ws::ui
  DEPENDS ws::physics ws::gameplay ws::world ws::jobs)
if(TARGET test_voxel_mining)
  target_include_directories(test_voxel_mining PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_SOURCE_DIR}/libs/physics/include")
endif()

ws_add_test(voxel_terrain_import
  SOURCES src/world.cpp src/terrain_import.cpp src/terrain_world_io.cpp
          tests/test_terrain_import.cpp
  LINK ws::ui
  DEPENDS ws::physics ws::gameplay ws::world ws::jobs ws::rgba_terrain_core
          ws::image)
if(TARGET test_voxel_terrain_import)
  target_include_directories(test_voxel_terrain_import PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_SOURCE_DIR}/libs/physics/include")
endif()

# T2.3: bounded generation/integration/unload on the same ws::jobs pool as
# meshing. The generators in this suite are tiny deterministic chunks; no GPU.
ws_add_test(voxel_streaming
  SOURCES src/world.cpp src/chunk_streamer.cpp tests/test_chunk_streamer.cpp
  LINK ws::ui
  DEPENDS ws::physics ws::gameplay ws::world ws::jobs)
if(TARGET test_voxel_streaming)
  target_include_directories(test_voxel_streaming PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_SOURCE_DIR}/libs/physics/include")
  target_link_libraries(test_voxel_streaming PRIVATE Threads::Threads)
endif()

# T2.4: production sampler regions become owned chunks without World or PNG
# access. Streaming integration drives signed coordinates and the finite edge.
ws_add_test(voxel_production_terrain
  SOURCES src/world.cpp src/production_terrain.cpp src/chunk_streamer.cpp
          tests/test_production_terrain.cpp
  LINK ws::ui
  DEPENDS ws::physics ws::gameplay ws::world ws::jobs ws::rgba_terrain_core)
if(TARGET test_voxel_production_terrain)
  target_include_directories(test_voxel_production_terrain PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_SOURCE_DIR}/libs/physics/include")
  target_link_libraries(test_voxel_production_terrain PRIVATE Threads::Threads)
endif()

# T2.8: safe sampler-only spawn and collision/entry boundaries.
ws_add_test(voxel_production_spawn
  SOURCES src/world.cpp src/production_terrain.cpp src/production_spawn.cpp
          tests/test_production_spawn.cpp
  LINK ws::ui
  DEPENDS ws::physics ws::gameplay ws::world ws::jobs ws::rgba_terrain_core)
if(TARGET test_voxel_production_spawn)
  target_include_directories(test_voxel_production_spawn PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_SOURCE_DIR}/libs/physics/include")
  target_link_libraries(test_voxel_production_spawn PRIVATE Threads::Threads)
endif()

# T2.8: the production walk's real-time accounting is testable without a GPU.
ws_add_test(voxel_walk_bench
  SOURCES tests/test_walk_bench.cpp
  LINK ws::ui
  DEPENDS ws::physics ws::gameplay)
if(TARGET test_voxel_walk_bench)
  target_include_directories(test_voxel_walk_bench PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_SOURCE_DIR}/libs/physics/include")
endif()

# T2.5: real signed vertical addresses and three-axis halo meshing.
ws_add_test(voxel_chunk_layout
  SOURCES src/world.cpp tests/test_chunk_layout.cpp
  LINK ws::ui
  DEPENDS ws::physics ws::gameplay ws::world ws::jobs)
if(TARGET test_voxel_chunk_layout)
  target_include_directories(test_voxel_chunk_layout PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_SOURCE_DIR}/libs/physics/include")
endif()

# T3.1: app-owned VXCH codec. The stable wire contract is documented beside
# ws::world, but block/biome IDs and storage stay in the application.
ws_add_test(voxel_chunk_codec
  SOURCES src/persistence/chunk_codec.cpp tests/test_chunk_codec.cpp
  LINK ws::ui
  DEPENDS ws::physics ws::world ws::jobs)
if(TARGET test_voxel_chunk_codec)
  target_include_directories(test_voxel_chunk_codec PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_SOURCE_DIR}/libs/physics/include")
endif()

# T3.2: atomic sparse region containers through the settings FileSystem seam.
ws_add_test(voxel_region_store
  SOURCES src/persistence/chunk_codec.cpp src/persistence/region_store.cpp
          tests/test_region_store.cpp
  LINK ws::ui
  DEPENDS ws::physics ws::world ws::jobs ws::settings)
if(TARGET test_voxel_region_store)
  target_include_directories(test_voxel_region_store PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_SOURCE_DIR}/libs/physics/include")
endif()

# T3.3: saved-first acquisition and edited-only, revision-safe persistence.
ws_add_test(voxel_saved_source
  SOURCES src/world.cpp src/chunk_streamer.cpp
          src/persistence/chunk_codec.cpp src/persistence/region_store.cpp
          src/persistence/saved_chunk_source.cpp
          tests/test_saved_chunk_source.cpp
  LINK ws::ui
  DEPENDS ws::physics ws::gameplay ws::world ws::jobs ws::settings)
if(TARGET test_voxel_saved_source)
  target_include_directories(test_voxel_saved_source PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_SOURCE_DIR}/libs/physics/include")
  target_link_libraries(test_voxel_saved_source PRIVATE Threads::Threads)
endif()

# T3.4: bounded asynchronous snapshots, recovery ordering and save lifecycle.
ws_add_test(voxel_chunk_saver
  SOURCES src/world.cpp src/persistence/chunk_codec.cpp
          src/persistence/region_store.cpp src/persistence/saved_chunk_source.cpp
          src/persistence/chunk_saver.cpp src/persistence/session_snapshot.cpp
          src/persistence/world_manifest.cpp
          tests/test_chunk_saver.cpp
  LINK ws::ui
  DEPENDS ws::physics ws::gameplay ws::world ws::jobs ws::settings ws::platform)
if(TARGET test_voxel_chunk_saver)
  target_include_directories(test_voxel_chunk_saver PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_SOURCE_DIR}/libs/physics/include")
  target_link_libraries(test_voxel_chunk_saver PRIVATE Threads::Threads)
endif()

# T3.5: bounded quarantine/regeneration, disk-worker isolation, failure
# rollback and owner adoption only after a durable recovered region commits.
ws_add_test(voxel_chunk_recovery
  SOURCES src/world.cpp src/chunk_streamer.cpp
          src/persistence/chunk_codec.cpp src/persistence/region_store.cpp
          src/persistence/saved_chunk_source.cpp
          src/persistence/chunk_saver.cpp src/persistence/session_snapshot.cpp
          src/persistence/world_manifest.cpp
          tests/test_chunk_recovery.cpp
  LINK ws::ui
  DEPENDS ws::physics ws::gameplay ws::world ws::jobs ws::settings ws::platform)
if(TARGET test_voxel_chunk_recovery)
  target_include_directories(test_voxel_chunk_recovery PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_SOURCE_DIR}/libs/physics/include")
  target_link_libraries(test_voxel_chunk_recovery PRIVATE Threads::Threads)
endif()

# T3.6: complete versioned player/world session documents and migrations.
ws_add_test(voxel_session_persistence
  SOURCES src/persistence/session_snapshot.cpp
          tests/test_session_persistence.cpp
  LINK ws::ui
  DEPENDS ws::physics ws::gameplay ws::world ws::jobs ws::settings)
if(TARGET test_voxel_session_persistence)
  target_include_directories(test_voxel_session_persistence PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_SOURCE_DIR}/libs/physics/include")
endif()

# T3.7: stable-ID world catalog, atomic metadata and recorded-file-only deletion.
ws_add_test(voxel_world_manifest
  SOURCES src/persistence/world_manifest.cpp
          tests/test_world_manifest.cpp
  LINK ws::settings
  DEPENDS ws::settings)
if(TARGET test_voxel_world_manifest)
  target_include_directories(test_voxel_world_manifest PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
endif()

# T3.7: serialized browser jobs keep native confirmation and catalog writes off
# the render thread; tests script the platform dialog and use a fake filesystem.
ws_add_test(voxel_world_browser
  SOURCES src/persistence/world_manifest.cpp
          src/persistence/world_browser.cpp
          tests/test_world_browser.cpp
  LINK ws::platform
  DEPENDS ws::jobs ws::settings ws::platform)
if(TARGET test_voxel_world_browser)
  target_include_directories(test_voxel_world_browser PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
  target_link_libraries(test_voxel_world_browser PRIVATE Threads::Threads)
  voxel_use_strings(test_voxel_world_browser)
endif()

# Opt-in Release benchmarks; deliberately not CTest tests. The layout bench
# samples the production plan once, then compares equal-resident-volume section
# layouts. The generation bench times cumulative T2.6 passes over a fixed 3x3
# signed area and measures byte comparison separately from generation.
if(NOT ANDROID)
  ws_add_app(voxel_chunk_layout_bench
    SOURCES src/world.cpp benchmarks/chunk_layout_bench.cpp
    DEPENDS ws::ui ws::physics ws::gameplay ws::world ws::jobs
            ws::rgba_terrain_core)
  target_include_directories(voxel_chunk_layout_bench PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_SOURCE_DIR}/libs/physics/include")
  target_link_libraries(voxel_chunk_layout_bench PRIVATE Threads::Threads)

  ws_add_app(voxel_production_terrain_bench
    SOURCES src/world.cpp src/production_terrain.cpp
            benchmarks/production_terrain_bench.cpp
    DEPENDS ws::ui ws::physics ws::gameplay ws::world ws::jobs
            ws::rgba_terrain_core)
  target_include_directories(voxel_production_terrain_bench PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_SOURCE_DIR}/libs/physics/include")
  target_link_libraries(voxel_production_terrain_bench PRIVATE Threads::Threads)
  target_compile_definitions(voxel_production_terrain_bench PRIVATE
    WS_VOXEL_BENCH_CONFIGURATION="$<CONFIG>")
endif()

# The frame harness: the app's own frame rendered headless on a real
# Vulkan device (lavapipe is enough) with the pixels READ BACK - the
# terrain/horizon/displacement pins behind the two field reports.
# Opt-in like ui_mesh_gpu (WS_VOXEL_GPU_TESTS), skips with a message
# when no device comes up.
option(WS_VOXEL_GPU_TESTS
  "Build the headless-GPU frame harness (needs a Vulkan device)" OFF)
if(WS_VOXEL_GPU_TESTS)
  # LINK is single-value (WsHelpers.cmake) - ws::ui carries the
  # default-link override (the TUs include renderer.cpp/world.cpp),
  # DEPENDS carries gfx/physics the same way the logic suite carries
  # its extras.
  ws_add_test(voxel_frame_gpu
    SOURCES src/renderer.cpp src/localized_font.cpp src/world.cpp
            tests/test_voxel_frame_gpu.cpp
    LINK ws::ui
    DEPENDS ws::gfx ws::physics ws::gameplay ws::world ws::jobs)
  if(TARGET test_voxel_frame_gpu)
    target_include_directories(test_voxel_frame_gpu PRIVATE
      "${CMAKE_CURRENT_SOURCE_DIR}/src"
      "${CMAKE_SOURCE_DIR}/libs/physics/include"
      "${CMAKE_SOURCE_DIR}/libs/ui/src")
    target_link_libraries(test_voxel_frame_gpu PRIVATE volk stb Threads::Threads)
    voxel_use_strings(test_voxel_frame_gpu)
  endif()
endif()
