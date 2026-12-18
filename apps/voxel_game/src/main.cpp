// apps/voxel_game - a first-person voxel sandbox on the ws stack.
//
// THE COMPOSITION (bounce's shape, four libs deep):
//   ws::ui      - the App shell (window, Vulkan, r2d/r3d), the HUD's
//                 text/line/quad draws, the input frame
//   ws::physics - backend-independent swept-AABB character collision
//                 against the voxel occupancy grid
//   ws::audio   - synthesized place/break one-shots
//   ws::core    - Result/Status logging on every fallible call
//
// THE SHELL (T1.2's decomposition): VoxelApp is a thin composition of
// testable modules, each owning one seam -
//   input_mapper.hpp      events + raw key state -> one frame's intents
//   gameplay_session.hpp  world + player + inventory + mining, no UI/GPU
//   game_state.hpp        the UI state machine (cursor/input ownership)
//   hud.hpp               crosshair/hotbar/stats painting
//   menus.hpp             entry/pause/settings/inventory painting + hits
//   screens.hpp           the per-state frame bodies
//   world_loader.hpp      the title screen's map lifecycle (terrain IO)
//   audio_bridge.hpp      the session's sound events -> the device
// This file keeps only the ws::ui::App hooks: setup, the frame's
// module wiring, and the fixed-tick dispatch.
#define _CRT_SECURE_NO_WARNINGS

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <optional>
#include <string>
#include <utility>

#include <ws/core/log.hpp>
#include <ws/input/event.hpp>
#include <ws/input/input.hpp>
#include <ws/math/vecmath.hpp>
#include <ws/ui/app.hpp>
#include <ws/ui/renderer2d.hpp>
#include <ws/ui/renderer3d.hpp>

#include "accessibility.hpp"
#include "audio_bridge.hpp"
#include "bench.hpp"
#include "captions.hpp"
#include "chunk_streamer.hpp"
#include "game_state.hpp"
#include "gameplay_session.hpp"
#include "hud.hpp"
#include "input_mapper.hpp"
#include "localization.hpp"
#include "perf.hpp"
#include "persistence/chunk_saver.hpp"
#include "persistence/saved_chunk_source.hpp"
#include "persistence/world_browser.hpp"
#include "production_spawn.hpp"
#include "production_terrain.hpp"
#include "renderer.hpp"
#include "screens.hpp"
#include "sealed_benchmark_scene.hpp"
#include "settings_menu.hpp"
#include "world_loader.hpp"
#include "walk_bench.hpp"

#ifdef __ANDROID__
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#endif
#include <android_native_app_glue.h>
#include <unistd.h>
#if defined(__clang__)
#pragma clang diagnostic pop
#endif
#endif

namespace {
namespace r2d = ws::ui::r2d;
namespace r3d = ws::ui::r3d;
constexpr std::uint32_t kSeed = 0xC0FFEEu;
constexpr int kWalkSpawnOriginZ = static_cast<int>(
    voxel::terrain_world_profile::kProductionOriginZ +
    voxel::terrain_world_profile::kProductionDepth - 1);

void append_codepoint(std::string& text, std::uint32_t codepoint) {
  char bytes[4]{};
  std::size_t count = 0;
  if (codepoint <= 0x7fu) {
    bytes[0] = static_cast<char>(codepoint);
    count = 1;
  } else if (codepoint <= 0x7ffu) {
    bytes[0] = static_cast<char>(0xc0u | (codepoint >> 6u));
    bytes[1] = static_cast<char>(0x80u | (codepoint & 0x3fu));
    count = 2;
  } else if (codepoint <= 0xffffu &&
             !(codepoint >= 0xd800u && codepoint <= 0xdfffu)) {
    bytes[0] = static_cast<char>(0xe0u | (codepoint >> 12u));
    bytes[1] = static_cast<char>(0x80u | ((codepoint >> 6u) & 0x3fu));
    bytes[2] = static_cast<char>(0x80u | (codepoint & 0x3fu));
    count = 3;
  } else if (codepoint <= 0x10ffffu) {
    bytes[0] = static_cast<char>(0xf0u | (codepoint >> 18u));
    bytes[1] = static_cast<char>(0x80u | ((codepoint >> 12u) & 0x3fu));
    bytes[2] = static_cast<char>(0x80u | ((codepoint >> 6u) & 0x3fu));
    bytes[3] = static_cast<char>(0x80u | (codepoint & 0x3fu));
    count = 4;
  }
  if (count != 0 && text.size() + count <= 64) {
    text.append(bytes, count);
  }
}

void erase_last_codepoint(std::string& text) {
  while (!text.empty()) {
    const char last = text.back();
    text.pop_back();
    if ((static_cast<unsigned char>(last) & 0xc0u) != 0x80u) break;
  }
}

void configure_startup_locale() {
  voxel::text::use_locale(std::getenv("WS_VOXEL_LOCALE"));
}
}  // namespace

class VoxelApp final : public ws::ui::App {
 public:
  explicit VoxelApp(const ws::ui::AppConfig& config)
      : App(config),
        world_browser_(persistence_files_, "saves", *message_boxes_),
        voxel_renderer_(jobs_),
        streamer_(jobs_, [](ws::world::ChunkCoord address,
                            const ws::jobs::CancelToken& cancel) {
          return voxel::World::generate_chunk(address, kSeed, cancel);
        }) {
    streamer_.set_unload_callback([this](int cx, int cz) {
      voxel_renderer_.unload_chunk(cx, cz);
    });
  }

  ~VoxelApp() override { shutdown_persistence(); }

 protected:
  void on_event(ws::input::Event& e) override {
    // Raw input reaches the mapper; it decides (with the state
    // machine's predicate) what accumulates as gameplay input and
    // what the modal UI captures. See input_mapper.hpp.
    ws::input::EventDispatcher d{e};
    (void)d.dispatch<ws::input::MouseMovedEvent>(
        [this](const ws::input::MouseMovedEvent& ev) {
          input_.mouse_moved(ev.x, ev.y, state_.gameplay_input());
          return false;  // not consumed: the shell keeps its bookkeeping
        });
    (void)d.dispatch<ws::input::MouseButtonPressedEvent>(
        [this](const ws::input::MouseButtonPressedEvent& ev) {
          return input_.mouse_button_pressed(ev.button == 0,
                                             state_.modal_ui());
        });
    (void)d.dispatch<ws::input::TextInputEvent>(
        [this](const ws::input::TextInputEvent& ev) {
          if (state_.current() != voxel::game::GameState::EntryMenu ||
              world_browser_.busy()) {
            return false;
          }
          append_codepoint(world_name_input_, ev.codepoint);
          return true;
        });
    (void)d.dispatch<ws::input::KeyPressedEvent>(
        [this](const ws::input::KeyPressedEvent& ev) {
          if (state_.current() != voxel::game::GameState::EntryMenu ||
              world_browser_.busy() || ev.keycode != 259) {  // GLFW backspace
            return false;
          }
          erase_last_codepoint(world_name_input_);
          return true;
        });
  }

  void on_setup() override {
    install_job_system(jobs_);
    voxel_renderer_.set_occlusion_enabled(
        voxel::bench::bench_occlusion_enabled_from_env());
    if (state_.current() == voxel::game::GameState::EntryMenu) {
      (void)world_browser_.reload();
    }
    // A benchmark distance override changes only the view range; the
    // world, seed, spawn point and camera orientation remain identical
    // between runs.
    const float requested =
        voxel::bench::bench_render_distance_from_env();
    if (requested > 0.0f) {
      render_distance_override_ = std::clamp(requested, 16.0f, 512.0f);
      settings_.render_distance = *render_distance_override_;
    }

    // --- the world --------------------------------------------------------
    const auto generation_start = std::chrono::steady_clock::now();
    const float bench_seconds = voxel::bench::bench_seconds_from_env();
    const bool production_walk = voxel::bench::bench_production_walk_from_env();
    const bool sealed_benchmark = bench_seconds > 0.0f && !production_walk &&
        voxel::bench::bench_sealed_scene_from_env();
    const bool terrain_requested = voxel::loader::WorldLoader::
        env_terrain_requested("WS_VOXEL_TERRAIN_PNG",
                              "WS_VOXEL_TERRAIN_META",
                              "WS_VOXEL_TERRAIN_VOXELS");
    if (terrain_requested || (bench_seconds > 0.0f && !production_walk)) {
      state_.enter_world();
    }
    if (!terrain_requested &&
        state_.current() != voxel::game::GameState::EntryMenu) {
      // The compatibility world starts from the legacy seed region. T2.3
      // streams beyond it; PNG imports stay authoritative and are not handed
      // to the procedural generator (direct sampler regions are T2.4).
      streamer_enabled_ = true;
      session_.generate(kSeed);
    } else if (terrain_requested) {
      // PNG + metadata are authoritative (the optional voxel artifact
      // only validates); world_loader owns the env-var contract.
      if (const auto failure = voxel::loader::WorldLoader::import_env_terrain(
              session_.world(), std::getenv("WS_VOXEL_TERRAIN_PNG"),
              std::getenv("WS_VOXEL_TERRAIN_META"),
              std::getenv("WS_VOXEL_TERRAIN_VOXELS"));
          !failure.empty()) {
        ws::core::error("voxel: {}", failure);
        dead_ = true;
        return;
      }
    } else if (production_walk && bench_seconds > 0.0f) {
      // Start at the south edge so six metres/second for ten minutes remains
      // inside the finite plan while looking and walking toward negative Z.
      loader_.set_seed(kSeed);
      loader_.start_play(0, kWalkSpawnOriginZ);
    }
    world_loaded_ =
        state_.current() != voxel::game::GameState::EntryMenu;
    if (world_loaded_) {
      voxel::ChunkStreamer::Config stream_config;
      stream_config.view_radius = std::max(1, static_cast<int>(
          settings_.render_distance / static_cast<float>(voxel::kChunkSizeX)));
      stream_config.keep_radius = stream_config.view_radius + 2;
      streamer_.set_config(stream_config);
      const float generation_ms =
          voxel::perf::ms_since(generation_start);
      // The player queries the world's chunk storage directly. Terrain
      // is not represented by rigid bodies; the general physics world
      // remains available to other gameplay entities when they appear.
      session_.spawn();
      if (sealed_benchmark) {
        voxel::bench::make_sealed_scene(session_.world());
        if (!voxel::bench::spawn_sealed_player(session_.player())) {
          ws::core::error("voxel: sealed benchmark spawn failed");
          dead_ = true;
          return;
        }
      }
      voxel::perf::FrameTimings startup_metrics{};
      voxel_renderer_.rebuild_all(session_.world(), &startup_metrics);
      // The per-chunk averages divide by the loaded count, which follows
      // the loader rather than a fixed extent (a streamed world would
      // otherwise report a per-chunk cost for chunks that never loaded).
      const float chunk_count =
          static_cast<float>(session_.world().chunk_count());
      ws::core::info(
          "voxel: startup generation {:.2f} ms ({:.3f} ms/chunk); "
          "CPU meshing {:.2f} ms ({:.3f} ms/chunk); "
          "CPU upload {:.2f} ms, {} bytes",
          generation_ms, generation_ms / chunk_count,
          startup_metrics.cpu_mesh_ms,
          startup_metrics.cpu_mesh_ms / chunk_count,
          startup_metrics.upload_ms, startup_metrics.upload_bytes);
    }

    // --- the one-time GPU assets ------------------------------------------
    if (const auto outline = voxel::create_target_outline()) {
      target_outline_ = *outline;
    } else {
      ws::core::warn("voxel: target outline mesh unavailable");
    }
    voxel_renderer_.load_crack_overlay();
    font_ = voxel::load_hud_font();
    voxel::ui_theme::apply_palette(settings_.color_palette);
    voxel::ui_theme::apply_reduced_motion(settings_.reduced_motion);
    captions_.set_enabled(settings_.captions);
    tile_textures_ = voxel::load_tile_textures();
    for (int i = 0; i < voxel::atlas::kTileCount; ++i) {
      if (tile_textures_[i].id == 0) {
        ws::core::warn("voxel: tile {} fell back to white - flat tint", i);
      }
    }
    terrain_atlas_ = voxel::load_terrain_atlas();
    if (terrain_atlas_.id == 0) {
      ws::core::warn("voxel: combined terrain atlas fell back to white");
    }

    // --- audio: reusable DSP + geometry-derived early reflections ----------
    (void)audio_.init();

    // The title opens on the manifest's world list. PNG generation/loading is an
    // explicit optional preview overlay and never selects or creates a world.

    // --- the gameplay pointer: hidden from the first frame ----------------
    set_cursor_mode(state_.modal_ui() ? ws::ui::CursorMode::normal
                                      : ws::ui::CursorMode::hidden);

    // The scripted benchmark (WS_VOXEL_BENCH=<seconds>): the frame loop
    // feeds perf.hpp's counters and bench.hpp prints one CSV line per
    // second; request_stop lands at the end of the run.
    if (bench_seconds > 0.0f) {
      const auto frame = r2d::frame_size();
      if (production_walk) {
        voxel::walk::Config walk_config;
        walk_config.seconds = bench_seconds;
        walk_.start(walk_config);
        std::printf(
            "walk:config,mode=production,clock=wall,input=forward+jump,"
            "seed=%u,spawn_origin_x=0,spawn_origin_z=%d,render_distance=%.1f,"
            "warmup_s=%.1f,total_s=%.1f\n",
            kSeed, kWalkSpawnOriginZ, settings_.render_distance,
            walk_config.warmup_seconds, walk_config.seconds);
        std::fflush(stdout);
      } else {
        voxel::bench::begin_run(bench_, benchmark_shadow_flags_,
                                 settings_.render_distance, bench_seconds,
                                 frame.width, frame.height);
      }
    }
  }

  void on_update() override {
    if (dead_) {
      return;
    }
    world_browser_.poll();
    if (play_requested_ && !world_browser_.busy()) {
      play_requested_ = false;
      const auto* selected = world_browser_.selected();
      if (world_browser_.last_succeeded() && selected != nullptr) {
        active_world_ = *selected;
        loader_.set_seed(active_world_.seed);
        loader_.start_play();
      }
    }
    const auto loader_state = loader_.poll();
    if (loader_state == voxel::loader::WorldLoader::State::PreviewReady) {
      voxel::screens::refresh_completed_preview(context());
    } else if (loader_state ==
               voxel::loader::WorldLoader::State::ProductionReady) {
      start_production_world();
    } else if (loader_state == voxel::loader::WorldLoader::State::Failed &&
               walk_.running()) {
      std::printf("walk:error,production preparation failed\n");
      std::fflush(stdout);
      request_stop();
      return;
    }
    poll_session_load();
    const auto now = std::chrono::steady_clock::now();
    const float dt =
        last_time_.has_value()
            ? std::chrono::duration<float>(now - *last_time_).count()
            : 0.0f;
    last_time_ = now;
    const float frame_dt = std::clamp(dt, 0.0f, 0.05f);
    captions_.set_enabled(settings_.captions);
    captions_.tick(frame_dt);
    const auto frame_t0 = std::chrono::steady_clock::now();

    voxel::perf::FrameTimings timings{};
    timings.wall_frame_ms = std::max(0.0f, dt * 1000.0f);
    collect_gpu_stats(timings);
    const auto priority = session_.player().eye_position();
    const float focus_x = awaiting_production_spawn_
        ? static_cast<float>(production_spawn_.x) + 0.5f : priority.x;
    const float focus_z = awaiting_production_spawn_
        ? static_cast<float>(production_spawn_.z) + 0.5f : priority.z;
    voxel_renderer_.set_priority_origin(focus_x, focus_z);
    if (streamer_enabled_ && world_loaded_) {
      streamer_.update(session_.world(), focus_x, focus_z);
      voxel_renderer_.request_dirty(session_.world(), 4);
      if (awaiting_production_spawn_) {
        const auto neighborhood = voxel::production_spawn_neighborhood(
            session_.world(), production_spawn_);
        const auto streaming = streamer_.stats();
        loader_.set_status(voxel::text::format(
            pending_saved_pose_
                ? voxel::strings::Id::session_streaming_saved_format
                : voxel::strings::Id::session_streaming_spawn_format,
            static_cast<unsigned>(neighborhood.resident),
            static_cast<unsigned>(neighborhood.required),
            static_cast<unsigned>(streaming.in_flight),
            static_cast<unsigned>(streaming.failures)));
        if (neighborhood.ready()) {
          bool entered = false;
          if (pending_saved_pose_) {
            const auto pose = *pending_saved_pose_;
            pending_saved_pose_.reset();
            entered = session_.restore_player_pose(pose);
            if (!entered) {
              // Never retarget a colliding saved pose. Keep the valid progress,
              // but permanently switch this entry to the sampler's safe spawn.
              production_spawn_ = loader_.production_spawn();
              loader_.set_status(voxel::text::get(
                  voxel::strings::Id::session_spawn_obstructed));
              ws::core::warn(
                  "voxel: saved player position failed residency/collision validation; using safe spawn");
            }
          } else {
            try {
              session_.spawn_at(production_spawn_.x, production_spawn_.ground_y,
                                production_spawn_.z);
              entered = true;
            } catch (const std::exception& exception) {
              loader_.set_status(voxel::text::format(
                  voxel::strings::Id::session_spawn_failed_format,
                  exception.what()));
              streamer_enabled_ = false;
              awaiting_production_spawn_ = false;
            }
          }
          if (entered) {
            awaiting_production_spawn_ = false;
            session_save_ready_ = true;
            state_.enter_world();
            loader_.set_status(
                voxel::text::get(voxel::strings::Id::session_world_ready));
          }
        }
      }
    }
    voxel_renderer_.process_completed(session_.world(), &timings);

    const r2d::FrameSize frame = r2d::frame_size();
    const float fw = frame.width, fh = frame.height;

    // One frame's intents from the raw input; the scripted benchmark
    // drives the movement half through the same path and synthesizes
    // its edit cadence (place at :0, instant dig at :8).
    voxel::Player::MoveInput bench_move{};
    voxel::Player::MoveInput walk_move{};
    const voxel::Player::MoveInput* scripted = nullptr;
    bool instant_dig = false;
    if (bench_.running()) {
      bench_move = bench_.input(frame_dt);
      scripted = &bench_move;
    } else if (walk_.running()) {
      walk_move = walk_.input();
      scripted = &walk_move;
    }
    auto intents = input_.consume(ws::input::frame_input(), scripted,
                                  settings_, state_.gameplay_input());
    if (intents.toggle_debug_overlay) {
      debug_overlay_visible_ = !debug_overlay_visible_;
    }
    if (bench_.running() && bench_.wants_edit() && bench_.edit_ready()) {
      if ((bench_frame_ & 15) == 0) intents.place = true;
      if ((bench_frame_ & 15) == 8) {
        intents.mine_held = true;
        instant_dig = true;
      }
    }

    // --- the state dispatch ----------------------------------------------
    // The overlay keys run in every gameplay state except the entry
    // screen (whose frame never reaches the handlers).
    const auto previous_state = state_.current();
    if (state_.current() != voxel::game::GameState::EntryMenu &&
        voxel::screens::apply_overlay_keys(context(), intents)) {
      sync_cursor();
    }
    switch (state_.current()) {
      case voxel::game::GameState::EntryMenu:
        voxel::screens::run_entry(context(), fw, fh);
        break;
      case voxel::game::GameState::Settings:
        voxel::screens::run_settings(context(), intents, hud_context(), fw, fh);
        break;
      case voxel::game::GameState::Paused:
        voxel::screens::run_paused(context(), hud_context(), fw, fh);
        break;
      case voxel::game::GameState::Inventory:
      case voxel::game::GameState::Crafting:
        voxel::screens::run_inventory(context(), intents,
                                       hud_context(), fw, fh);
        break;
      case voxel::game::GameState::Playing:
        run_playing_frame(intents, instant_dig, frame_dt, fw, fh,
                          timings, frame_t0);
        break;
    }
    if (chunk_saver_) {
      if (session_save_ready_) {
        if (previous_state != voxel::game::GameState::Paused &&
            state_.current() == voxel::game::GameState::Paused) {
          chunk_saver_->request_flush();
        }
        // Run after state dispatch so this frame's edits are in the snapshot.
        // Disk I/O and serialization remain on the saver's dedicated worker.
        refresh_session_snapshot();
        chunk_saver_->update(session_.world(), dt, session_snapshot_);
      }
      if (const auto error = chunk_saver_->take_error()) {
        ws::core::error("voxel: asynchronous save failed: {}", error->message);
      }
      if (const auto notice = chunk_saver_->take_recovery_notice()) {
        recovery_notice_ = voxel::text::format(
            voxel::strings::Id::hud_recovery_format,
            static_cast<unsigned>(notice->recovered_chunks));
        recovery_notice_seconds_ = 8.0f;
        ws::core::warn(
            "voxel: recovered {} damaged chunk(s); first at {},{}; "
            "quarantine '{}'; reason: {}",
            notice->recovered_chunks, notice->coord.x, notice->coord.z,
            notice->quarantine_path, notice->reason);
      }
      // Loading and modal states retain the message. Only visible gameplay
      // advances its countdown, so recovery cannot expire before it is shown.
      if (state_.current() == voxel::game::GameState::Playing &&
          recovery_notice_seconds_ > 0.0f) {
        recovery_notice_seconds_ -= dt;
        if (recovery_notice_seconds_ <= 0.0f) recovery_notice_.clear();
      }
    }
    sync_cursor();
    if (quit_requested_) request_stop();
  }

  [[nodiscard]] bool wants_frame() const override {
    return loader_.generating() || world_browser_.busy() || play_requested_ ||
           session_load_pending_ || (streamer_enabled_ && world_loaded_);
  }

 private:
  void refresh_session_snapshot() {
    auto& snapshot = session_snapshot_;
    snapshot.player = session_.player().pose();
    snapshot.game_time_seconds = session_.game_time_seconds();
    snapshot.hotbar_slot = session_.hotbar();
    snapshot.settings = settings_;
    for (std::size_t i = 0; i < voxel::kInventorySize; ++i) {
      snapshot.inventory[i] = session_.inventory().slot(i);
    }
  }

  void poll_session_load() {
    if (!session_load_pending_ || !chunk_saver_) return;
    auto result = chunk_saver_->take_session_load();
    if (!result) return;
    session_load_pending_ = false;
    if (!result->has_value()) {
      loader_.set_status(voxel::text::format(
          voxel::strings::Id::session_load_failed_format,
          result->error().message.c_str()));
      ws::core::error("voxel: session load rejected: {}", result->error().message);
      return;
    }

    auto loaded = std::move(**result);
    production_spawn_ = loader_.production_spawn();
    pending_saved_pose_.reset();
    if (loaded.found) {
      session_snapshot_ = std::move(loaded.snapshot);
      settings_ = session_snapshot_.settings;
      voxel::text::use_language(settings_.language);
      voxel::prepare_localized_font(font_);
      voxel::ui_theme::apply_palette(settings_.color_palette);
      voxel::ui_theme::apply_reduced_motion(settings_.reduced_motion);
      captions_.set_enabled(settings_.captions);
      if (render_distance_override_) {
        settings_.render_distance = *render_distance_override_;
      }
      session_snapshot_.settings = settings_;
      voxel::Inventory restored_inventory;
      for (std::size_t i = 0; i < voxel::kInventorySize; ++i) {
        restored_inventory.mutable_slot(i) = session_snapshot_.inventory[i];
      }
      if (!session_.restore_progress(restored_inventory,
                                     session_snapshot_.hotbar_slot,
                                     session_snapshot_.game_time_seconds)) {
        // The worker already validated these fields; keep this guard at the
        // owner boundary and never autosave over a session that was not adopted.
        loader_.set_status(
            voxel::text::get(voxel::strings::Id::session_adopt_failed));
        ws::core::error("voxel: validated session progress could not be adopted");
        return;
      }

      if (session_snapshot_.player) {
        const auto& position = session_snapshot_.player->position;
        const double x = std::floor(static_cast<double>(position.x));
        const double z = std::floor(static_cast<double>(position.z));
        constexpr auto kMinX = voxel::terrain_world_profile::kProductionOriginX;
        constexpr auto kMinZ = voxel::terrain_world_profile::kProductionOriginZ;
        constexpr auto kMaxX = kMinX +
            voxel::terrain_world_profile::kProductionWidth;
        constexpr auto kMaxZ = kMinZ +
            voxel::terrain_world_profile::kProductionDepth;
        if (x >= static_cast<double>(kMinX) && x < static_cast<double>(kMaxX) &&
            z >= static_cast<double>(kMinZ) && z < static_cast<double>(kMaxZ)) {
          // ground_y is only the descriptor's validity sentinel here. Exact Y,
          // velocity and look are restored from pending_saved_pose_ below.
          production_spawn_ = {static_cast<int>(x), 1, static_cast<int>(z)};
          pending_saved_pose_ = session_snapshot_.player;
        }
      }
    } else {
      session_snapshot_ = voxel::persistence::default_session_snapshot(
          session_snapshot_.identity);
      session_snapshot_.created_unix_seconds =
          std::chrono::duration_cast<std::chrono::seconds>(
              std::chrono::system_clock::now().time_since_epoch()).count();
      session_snapshot_.settings = settings_;
    }
    if (active_world_.id != 0) {
      // The manifest owns display metadata. In particular, a v1 session's
      // migration defaults never replace the managed world's real name/date.
      session_snapshot_.world_name = active_world_.name;
      session_snapshot_.created_unix_seconds = active_world_.created_unix_seconds;
    }

    voxel::ChunkStreamer::Config config;
    config.view_radius = std::max(1, static_cast<int>(
        settings_.render_distance / static_cast<float>(voxel::kChunkSizeX)));
    config.keep_radius = config.view_radius + 2;
    streamer_.set_config(config);
    world_loaded_ = true;
    streamer_enabled_ = true;
    awaiting_production_spawn_ = true;
    loader_.set_status(voxel::text::get(
        pending_saved_pose_ ? voxel::strings::Id::session_loaded_saved
                            : voxel::strings::Id::session_loaded_spawn));
  }

  void shutdown_persistence() {
    if (!chunk_saver_) return;
    // No new admission or eviction may race the final owner-thread drain.
    streamer_enabled_ = false;
    streamer_.clear();
    if (session_save_ready_) {
      refresh_session_snapshot();
      if (const auto saved = chunk_saver_->flush(session_.world(),
                                                 session_snapshot_);
          !saved) {
        ws::core::error("voxel: orderly-exit save failed: {}",
                        saved.error().message);
      }
    }
    session_save_ready_ = false;
    session_load_pending_ = false;
    awaiting_production_spawn_ = false;
    pending_saved_pose_.reset();
    chunk_saver_.reset();
  }

  void start_production_world() {
    shutdown_persistence();
    const auto sampler = loader_.sampler();
    if (!sampler || loader_.production_spawn().ground_y < 0) {
      loader_.set_status(
          voxel::text::get(voxel::strings::Id::session_no_sampler));
      return;
    }
    production_spawn_ = loader_.production_spawn();
    const voxel::ProductionTerrainGenerator generator{sampler};
    const voxel::persistence::WorldIdentity identity{
        loader_.seed(), voxel::terrain_world_profile::kGeneratorVersion,
        voxel::terrain_world_profile::kContentVersion};
    const bool managed_world = active_world_.id != 0;
    const std::string root = managed_world
        ? world_browser_.save_root() + "/" + active_world_.path
        : voxel::persistence::world_root(loader_.seed());
    voxel::persistence::ChunkSaveService::Config save_config;
    save_config.world_root = root;
    if (managed_world) {
      save_config.manifest_path = world_browser_.save_root() + "/worlds.json";
      save_config.world_id = active_world_.id;
    }
    chunk_saver_ = std::make_unique<voxel::persistence::ChunkSaveService>(
        persistence_files_, identity, std::move(save_config));
    session_snapshot_ = voxel::persistence::default_session_snapshot(identity);
    session_snapshot_.world_name = managed_world
        ? active_world_.name
        : voxel::text::get(voxel::strings::Id::session_default_world);
    session_snapshot_.created_unix_seconds = active_world_.created_unix_seconds;
    chunk_saver_->request_session_load();
    auto* const saver = chunk_saver_.get();
    auto source = std::make_shared<voxel::persistence::SavedChunkSource>(
        persistence_files_, root + "/regions", identity,
        [saver](const voxel::Chunk& replacement,
                const ws::core::Error& damaged_error) {
          return saver->recover_corrupt_chunk(replacement, damaged_error);
        });
    // Reads and replacement generation join the bounded streamer jobs. Only
    // after the saver's distinct disk worker quarantines and commits recovery
    // can the result return for owner adoption. Shutdown clears these jobs
    // before resetting the saver captured above.
    streamer_.reset_source(
        [source = std::move(source), generator](
            ws::world::ChunkCoord address,
            const ws::jobs::CancelToken& cancel) {
          return source->load_or_generate(
              address, cancel,
              [generator](ws::world::ChunkCoord requested,
                          const ws::jobs::CancelToken& token) {
                return generator.generate(requested, token);
              });
        },
        voxel::production_plan_contains);
    voxel_renderer_.destroy_all();
    session_.world().reset_empty();
    session_.world().set_horizontal_bounds(voxel::World::HorizontalBounds{
        static_cast<int>(voxel::terrain_world_profile::kProductionOriginX),
        static_cast<int>(voxel::terrain_world_profile::kProductionOriginZ),
        static_cast<int>(voxel::terrain_world_profile::kProductionOriginX +
                         voxel::terrain_world_profile::kProductionWidth),
        static_cast<int>(voxel::terrain_world_profile::kProductionOriginZ +
                         voxel::terrain_world_profile::kProductionDepth)});
    voxel::ChunkStreamer::Config config;
    config.view_radius = std::max(1, static_cast<int>(
        settings_.render_distance / static_cast<float>(voxel::kChunkSizeX)));
    config.keep_radius = config.view_radius + 2;
    streamer_.set_config(config);
    world_loaded_ = false;
    streamer_enabled_ = false;
    session_save_ready_ = false;
    session_load_pending_ = true;
    awaiting_production_spawn_ = false;
    loader_.set_status(voxel::text::get(voxel::strings::Id::session_loading));
  }

  // --- the playing frame ----------------------------------------------------
  void run_playing_frame(const voxel::input::Intents& intents,
                         bool instant_dig, float frame_dt, float fw,
                         float fh, voxel::perf::FrameTimings& timings,
                         std::chrono::steady_clock::time_point frame_t0) {
    const auto phys_t0 = std::chrono::steady_clock::now();
    session_.tick(intents, frame_dt, instant_dig);
    timings.physics_ms = voxel::perf::ms_since(phys_t0);
    audio_.set_listener(session_.player().eye_position(),
                        session_.player().look_direction());
    for (const auto& edit : session_.take_edits()) {
      voxel_renderer_.request_rebuild_chunk(session_.world(), edit.chunk_x,
                                            edit.chunk_y, edit.chunk_z);
    }
    for (const auto& sound : session_.take_sounds()) {
      captions_.push(sound, session_.player().eye_position(),
                     session_.player().look_direction());
      audio_.play(sound, session_.world(),
                  session_.player().eye_position());
    }

    timings.draw_ms = voxel::screens::draw_world_frame(
        context(), fw, fh, &last_counters_);
    // Voxel terrain and the character controller use direct grid
    // queries; neither allocates rigid bodies.
    last_counters_.bodies = 0;

    const auto view = voxel::accessibility::ui_view(fw, fh, settings_.ui_scale);
    r2d::begin(view.camera());
    r2d::set_layer(10);
    const auto hud = hud_context();
    voxel::hud::draw(hud, font_, view.width, view.height);
    r2d::end();
    close_frame(timings, frame_t0, frame_dt);
  }

  // --- the wiring helpers ------------------------------------------------------
  [[nodiscard]] voxel::screens::Context context() {
    return {&session_,
            &voxel_renderer_,
            &input_,
            &loader_,
            &settings_,
            &settings_navigation_,
            &state_,
            &benchmark_shadow_flags_,
            &tile_textures_,
            &terrain_atlas_,
            &font_,
            &target_outline_,
            &world_loaded_,
            &entry_preview_loaded_,
            &terrain_preview_texture_,
            &combined_rgb_preview_,
            &world_browser_,
            &world_name_input_,
            &world_page_,
            &play_requested_,
            &quit_requested_};
  }

  [[nodiscard]] voxel::hud::HudContext hud_context() {
    fps_.tick();
    voxel::hud::HudContext hud{
        &session_.inventory(), session_.hotbar(), &session_.mining(),
        &session_.player(),    &tile_textures_,   &last_timings_,
        &last_counters_,       &frame_percentiles_,
        &gpu_frame_percentiles_, fps_.fps(), gpu_timing_supported_,
        gpu_frame_valid_,      last_gpu_frame_ms_,
        recovery_notice_.empty() ? nullptr : &recovery_notice_,
        &captions_, settings_.reduced_motion, debug_overlay_visible_};
    return hud;
  }

  // The cursor mode always equals state_.modal_ui(); re-set it only on
  // a change so the platform seam is not spammed per frame.
  void sync_cursor() {
    const bool modal = state_.modal_ui();
    if (modal == last_cursor_modal_) return;
    last_cursor_modal_ = modal;
    set_cursor_mode(modal ? ws::ui::CursorMode::normal
                          : ws::ui::CursorMode::hidden);
  }

  void collect_gpu_stats(voxel::perf::FrameTimings& timings) {
    // Renderer statistics expose only completed query results. The
    // serial prevents repeatedly counting the same resolved sample.
    const auto stats = r2d::stats();
    gpu_timing_supported_ = stats.gpu_timing_supported;
    if (stats.gpu_frame_valid &&
        stats.gpu_frame_serial != last_gpu_frame_serial_) {
      last_gpu_frame_serial_ = stats.gpu_frame_serial;
      last_gpu_frame_ms_ = stats.gpu_frame_ms;
      gpu_frame_valid_ = true;
      timings.gpu_frame_ms = stats.gpu_frame_ms;
      timings.gpu_frame_valid = true;
      gpu_frame_times_.add(stats.gpu_frame_ms);
    }
  }

  void close_frame(voxel::perf::FrameTimings& timings,
                   std::chrono::steady_clock::time_point frame_t0,
                   float frame_dt) {
    // Refresh percentiles from the preceding window first, then close
    // this frame's timer so the occasional bounded sort is included in
    // frame cost.
    const auto percentile_now = std::chrono::steady_clock::now();
    if (percentile_clock_.time_since_epoch().count() == 0 ||
        percentile_now - percentile_clock_ >= std::chrono::seconds(1)) {
      frame_percentiles_ = frame_times_.percentiles();
      gpu_frame_percentiles_ = gpu_frame_times_.percentiles();
      percentile_clock_ = percentile_now;
    }
    timings.total_ms = voxel::perf::ms_since(frame_t0);
    last_timings_ = timings;
    frame_times_.add(timings.total_ms);
    if (bench_.running()) {
      ++bench_frame_;
      bench_.frame(frame_dt, timings, last_counters_);
      if (bench_.advance_phase(frame_dt)) {
        bench_.finish();
        request_stop();
      }
    } else if (walk_.running()) {
      const auto generation = streamer_.stats();
      const auto meshing = voxel_renderer_.mesh_stats();
      voxel::walk::Observation observation;
      observation.position = session_.player().position();
      observation.grounded = session_.player().grounded();
      observation.resident_chunks = session_.world().chunk_count();
      observation.generation_in_flight = generation.in_flight;
      observation.mesh_queued = meshing.queued;
      observation.mesh_completed = meshing.completed;
      observation.mesh_tracked = meshing.tracked;
      observation.gpu_meshes = voxel_renderer_.chunk_meshes().size();
      observation.generation_requests = generation.requests;
      observation.generation_completions = generation.completions;
      observation.generation_failures = generation.failures;
      observation.generation_discards = generation.discards;
      observation.unloads = generation.unloads;
      walk_.frame(static_cast<double>(timings.wall_frame_ms) * 0.001,
                  timings, observation);
      if (!walk_.running()) {
        walk_.finish();
        request_stop();
      }
    }
  }

  // --- the state -----------------------------------------------------------------
  // Declaration order is teardown order's contract: the explicit destructor
  // stops admission, drains saves, then streamer/renderer join their handles
  // before the shared pool and persistence seam are destroyed.
  ws::settings::StdFileSystem persistence_files_{};
  std::unique_ptr<ws::platform::MessageBoxes> message_boxes_ =
      ws::platform::make_message_boxes();
  voxel::persistence::WorldBrowser world_browser_;
  ws::jobs::JobSystem jobs_{};
  voxel::session::Session session_{};
  voxel::VoxelRenderer voxel_renderer_;
  voxel::ChunkStreamer streamer_;
  std::unique_ptr<voxel::persistence::ChunkSaveService> chunk_saver_;
  voxel::persistence::WorldEntry active_world_{};
  voxel::persistence::SessionSnapshot session_snapshot_{};
  std::string world_name_input_ =
      voxel::text::get(voxel::strings::Id::entry_default_world_name);
  int world_page_ = 0;
  bool play_requested_ = false;
  std::optional<float> render_distance_override_{};
  voxel::settings_menu::Settings settings_{};
  voxel::settings_menu::Navigation settings_navigation_{};
  voxel::game::StateMachine state_{};
  voxel::input::Mapper input_{};
  voxel::loader::WorldLoader loader_{};
  voxel::audio_bridge::Bridge audio_{};
  voxel::captions::Queue captions_{};
  voxel::hud::FpsCounter fps_{};
  std::string recovery_notice_;
  bool debug_overlay_visible_ = false;
  float recovery_notice_seconds_ = 0.0f;

  bool world_loaded_ = false;
  bool streamer_enabled_ = false;
  bool session_load_pending_ = false;
  bool session_save_ready_ = false;
  bool awaiting_production_spawn_ = false;
  std::optional<ws::physics3d::CharacterPose> pending_saved_pose_{};
  voxel::ProductionSpawn production_spawn_{};
  bool entry_preview_loaded_ = false;
  r2d::Texture terrain_preview_texture_{};
  bool combined_rgb_preview_ = false;
  bool quit_requested_ = false;
  bool last_cursor_modal_ = true;
  bool dead_ = false;

  r3d::Mesh target_outline_{};
  std::array<r2d::Texture, voxel::atlas::kTileCount> tile_textures_{};
  r2d::Texture terrain_atlas_{};
  r2d::Font font_{};

  std::optional<std::chrono::steady_clock::time_point> last_time_{};

  // The perf instrumentation's last sample (perf.hpp) + the scripted
  // benchmark driver (bench.hpp; idle unless WS_VOXEL_BENCH is set).
  voxel::perf::FrameTimings last_timings_{};
  voxel::perf::Counters last_counters_{};
  voxel::perf::FrameTimeWindow frame_times_{};
  voxel::perf::FrameTimeWindow::Percentiles frame_percentiles_{};
  voxel::perf::FrameTimeWindow gpu_frame_times_{};
  voxel::perf::FrameTimeWindow::Percentiles gpu_frame_percentiles_{};
  std::uint64_t last_gpu_frame_serial_ = 0;
  float last_gpu_frame_ms_ = 0.0f;
  bool gpu_timing_supported_ = false;
  bool gpu_frame_valid_ = false;
  std::chrono::steady_clock::time_point percentile_clock_{};
  voxel::bench::Driver bench_{};
  voxel::walk::Driver walk_{};
  voxel::bench::ShadowFlags benchmark_shadow_flags_{};
  std::uint32_t bench_frame_ = 0;
};

#ifdef __ANDROID__
// The phone entry: the glue hands android_main the shell handle. The
// touch bridges to mouse button 0 in the ui backend (the bounce note),
// so tap-to-break works; the drag-look and the HUD are the next
// platform pass (the desktop look's seam does not exist yet).
extern "C" void android_main(android_app* app) {
  configure_startup_locale();
  chdir(app->activity->internalDataPath);
  ws::ui::AppConfig config;
  config.title = "ws voxel";
  config.app_handle = app;
  VoxelApp game{config};
  (void)game.run();
}
#else
int main() {
  configure_startup_locale();
  ws::ui::AppConfig config;
  config.title = "ws voxel";
  config.width = voxel::bench::bench_dimension_from_env(
      "WS_VOXEL_BENCH_WIDTH", 1280, 320, 7680);
  config.height = voxel::bench::bench_dimension_from_env(
      "WS_VOXEL_BENCH_HEIGHT", 720, 240, 4320);
  config.vsync = voxel::bench::bench_vsync_from_env(true);
  if (voxel::bench::bench_seconds_from_env() > 0.0f) {
    std::printf("bench:launch,width=%d,height=%d,vsync=%s\n",
                config.width, config.height,
                config.vsync ? "on" : "off");
    std::fflush(stdout);
  }
  VoxelApp game{config};
  return game.run();
}
#endif
