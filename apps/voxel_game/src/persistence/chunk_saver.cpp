#include "persistence/chunk_saver.hpp"

#include <algorithm>
#include <thread>
#include <utility>

#include <ws/jobs/errors.hpp>
#include <ws/platform/locations.hpp>

#include "persistence/world_manifest.hpp"

namespace voxel::persistence {
namespace {

[[nodiscard]] bool terminal(ws::jobs::JobState state) noexcept {
  return state == ws::jobs::JobState::done ||
         state == ws::jobs::JobState::failed ||
         state == ws::jobs::JobState::cancelled;
}

[[nodiscard]] bool same_vec(const ws::math::Vec3& a,
                            const ws::math::Vec3& b) noexcept {
  return a.x == b.x && a.y == b.y && a.z == b.z;
}

[[nodiscard]] bool same_session(const SessionSnapshot& a,
                                const SessionSnapshot& b) {
  if (a.identity.seed != b.identity.seed ||
      a.identity.generator_version != b.identity.generator_version ||
      a.identity.content_version != b.identity.content_version ||
      a.world_name != b.world_name ||
      a.created_unix_seconds != b.created_unix_seconds ||
      a.game_time_seconds != b.game_time_seconds ||
      a.hotbar_slot != b.hotbar_slot ||
      a.settings.mouse_sensitivity != b.settings.mouse_sensitivity ||
      a.settings.fov_degrees != b.settings.fov_degrees ||
      a.settings.render_distance != b.settings.render_distance ||
      a.player.has_value() != b.player.has_value() ||
      a.retained != b.retained) {
    return false;
  }
  if (a.player &&
      (!same_vec(a.player->position, b.player->position) ||
       !same_vec(a.player->velocity, b.player->velocity) ||
       a.player->yaw_radians != b.player->yaw_radians ||
       a.player->pitch_radians != b.player->pitch_radians)) {
    return false;
  }
  for (std::size_t i = 0; i < a.inventory.size(); ++i) {
    if (a.inventory[i].item != b.inventory[i].item ||
        a.inventory[i].count != b.inventory[i].count ||
        a.inventory[i].wear != b.inventory[i].wear) {
      return false;
    }
  }
  return true;
}

[[nodiscard]] std::string world_relative_path(std::string_view root,
                                              std::string_view path) {
  const std::string prefix = std::string{root} + "/";
  return path.starts_with(prefix) ? std::string{path.substr(prefix.size())}
                                  : std::string{};
}

void record_path(std::vector<std::string>& paths, std::string path) {
  if (path.empty()) return;
  if (std::find(paths.begin(), paths.end(), path) == paths.end()) {
    paths.push_back(std::move(path));
  }
}

void record_file_and_temp(std::vector<std::string>& paths, std::string path) {
  if (path.empty()) return;
  record_path(paths, path);
  record_path(paths, std::move(path) + ".tmp");
}

}  // namespace

ChunkSaveService::ChunkSaveService(ws::settings::FileSystem& files,
                                   WorldIdentity identity, Config config)
    : files_(files),
      identity_(identity),
      config_(config),
      world_root_(config.world_root.empty() ? world_root(identity.seed)
                                            : config.world_root),
      source_(files, world_root_ + "/regions", identity),
      session_path_(world_root_ + "/session.json"),
      recovery_root_(world_root_ + "/recovery") {
  config_.autosave_seconds = std::max(0.0f, config_.autosave_seconds);
  config_.max_queued_snapshots = std::max<std::size_t>(
      1, config_.max_queued_snapshots);
  config_.max_completions_per_update = std::max<std::size_t>(
      1, config_.max_completions_per_update);
  if (!config_.ensure_directory) {
    config_.ensure_directory = [](std::string_view path) {
      return ws::platform::ensure_directory(path);
    };
  }
}

ChunkSaveService::ChunkSaveService(ws::settings::FileSystem& files,
                                   WorldIdentity identity)
    : ChunkSaveService(files, identity, Config{}) {}

ChunkSaveService::~ChunkSaveService() {
  cancel();
  jobs_.wait_all();
}

ws::platform::Autosave ChunkSaveService::recovery() const {
  return ws::platform::Autosave{files_, session_path_, recovery_root_,
                                config_.recovery_clock,
                                config_.ensure_directory};
}

void ChunkSaveService::request_session_load() {
  if (session_load_requested_) return;
  session_load_requested_ = true;
  session_load_rejected_ = false;
  session_load_error_.reset();
  session_load_job_ = jobs_.submit<SessionLoad>(
      [this](ws::jobs::JobContext& context) -> ws::core::Result<SessionLoad> {
        if (context.cancelled()) {
          return ws::jobs::fail(ws::jobs::JobError::cancelled);
        }
        SessionLoad loaded;
        if (!files_.exists(session_path_)) return loaded;
        auto bytes = files_.read(session_path_);
        if (!bytes) {
          return ws::core::unexpected<ws::core::Error>(bytes.error());
        }
        auto snapshot = decode_session(*bytes, identity_);
        if (!snapshot) {
          return ws::core::unexpected<ws::core::Error>(snapshot.error());
        }
        loaded.found = true;
        loaded.snapshot = std::move(*snapshot);
        return loaded;
      });
}

std::optional<ws::core::Result<ChunkSaveService::SessionLoad>>
ChunkSaveService::take_session_load() {
  if (!session_load_job_ || !terminal(session_load_job_.state())) {
    return std::nullopt;
  }
  auto loaded = session_load_job_.take();
  session_load_job_ = {};
  if (!loaded) {
    session_load_rejected_ = true;
    session_load_error_ = loaded.error();
    note_error(loaded.error());
  }
  return std::optional<ws::core::Result<SessionLoad>>{std::move(loaded)};
}

ws::core::Result<Chunk> ChunkSaveService::recover_corrupt_chunk(
    Chunk replacement, ws::core::Error damaged_error) {
  auto job = jobs_.submit<Chunk>(
      [this, replacement = std::move(replacement),
       damaged_error = std::move(damaged_error)](ws::jobs::JobContext& context)
          -> ws::core::Result<Chunk> {
        if (context.cancelled()) {
          return ws::jobs::fail(ws::jobs::JobError::cancelled);
        }
        auto recovered = source_.recover_snapshot(replacement);
        if (!recovered) {
          return ws::core::unexpected<ws::core::Error>(
              std::move(recovered.error()));
        }
        // Reload before releasing the disk queue. A later recovery can replace
        // the region again, but cannot invalidate this owned durable result.
        auto durable = source_.load_saved(replacement.coord);
        if (!durable) return durable;
        if (recovered->replaced && !config_.manifest_path.empty()) {
          const std::string quarantine = world_relative_path(
              world_root_, recovered->quarantine_path);
          WS_TRY(update_world_file_inventory(files_, config_.manifest_path,
                                             config_.world_id, {quarantine}));
        }
        if (recovered->replaced) {
          std::scoped_lock lock{recovery_notice_mutex_};
          if (!recovery_notice_) {
            recovery_notice_ = RecoveryNotice{
                replacement.coord, 1, recovered->quarantine_path,
                damaged_error.message};
          } else {
            ++recovery_notice_->recovered_chunks;
          }
        }
        return durable;
      });

  // This is deliberately not JobHandle::wait(): the caller is a streamer job.
  // The independent disk pool can always finish its queued work, while this
  // streamer worker alone waits for the recovery Result it must return.
  while (!terminal(job.state())) std::this_thread::yield();
  return job.take();
}

ws::core::Result<ChunkSaveService::BatchResult> ChunkSaveService::run_batch(
    const Batch& batch, const ws::jobs::CancelToken& cancel) {
  if (cancel.cancelled()) return ws::jobs::fail(ws::jobs::JobError::cancelled);
  auto session_bytes = encode_session(batch.session);
  if (!session_bytes) {
    return ws::core::unexpected<ws::core::Error>(session_bytes.error());
  }
  WS_TRY(config_.ensure_directory(world_root_));
  WS_TRY(config_.ensure_directory(world_root_ + "/regions"));
  if (!config_.manifest_path.empty()) {
    // Record every prospective destination before the recovery/data writes.
    // Missing files are harmless on delete; unrecorded files are never removed.
    WS_TRY(update_world_file_inventory(files_, config_.manifest_path,
                                       config_.world_id,
                                       batch.manifest_files));
  }

  auto recovery = this->recovery();
  WS_TRY(recovery.snapshot(*session_bytes));

  BatchResult result;
  result.chunks.reserve(batch.snapshots.size());
  bool all_chunks_committed = true;
  for (const Snapshot& snapshot : batch.snapshots) {
    if (cancel.cancelled()) {
      return ws::jobs::fail(ws::jobs::JobError::cancelled);
    }
    ChunkOutcome outcome{snapshot.coord, snapshot.revision, {}};
    const auto saved = source_.save_snapshot(snapshot.chunk);
    if (!saved) {
      outcome.error = saved.error();
      all_chunks_committed = false;
    }
    result.chunks.push_back(std::move(outcome));
  }

  // A partial region batch never advances the session commit or clears the
  // recovery marker. Other chunks may still commit independently and are
  // acknowledged by their individual outcomes.
  if (all_chunks_committed) {
    if (cancel.cancelled()) {
      return ws::jobs::fail(ws::jobs::JobError::cancelled);
    }
    const auto session = files_.write(session_path_, *session_bytes);
    if (session) {
      result.session_committed = true;
    } else {
      result.session_error = session.error();
    }
  }
  return result;
}

ws::core::Result<int> ChunkSaveService::run_finish(
    const ws::jobs::CancelToken& cancel) {
  if (cancel.cancelled()) return ws::jobs::fail(ws::jobs::JobError::cancelled);
  auto recovery = this->recovery();
  const auto finished = recovery.finish();
  if (!finished) {
    return ws::core::unexpected<ws::core::Error>(finished.error());
  }
  return 0;
}

void ChunkSaveService::collect_batch() {
  if (!batch_job_ || !terminal(batch_job_.state())) return;
  auto result = batch_job_.take();
  batch_job_ = {};
  queued_snapshots_ = 0;
  session_result_ready_ = true;
  session_succeeded_ = false;
  session_error_.reset();

  if (!result) {
    for (const Completion& active : active_) {
      completed_.push_back(Completion{active.coord, active.revision,
                                      result.error()});
    }
    session_error_ = result.error();
  } else {
    for (ChunkOutcome& outcome : result->chunks) {
      completed_.push_back(Completion{outcome.coord, outcome.revision,
                                      std::move(outcome.error)});
    }
    session_succeeded_ = result->session_committed;
    session_error_ = std::move(result->session_error);
  }
  active_.clear();
}

void ChunkSaveService::collect_finish() {
  if (!finish_job_ || !terminal(finish_job_.state())) return;
  auto result = finish_job_.take();
  finish_job_ = {};
  if (!result) {
    note_error(result.error());
    retry_waiting_ = true;
    flush_requested_ = false;
    return;
  }
  ++recovery_finishes_;
  cycle_active_ = false;
  active_session_.reset();
  session_needs_commit_ = false;
  retry_waiting_ = false;
  flush_requested_ = false;
}

void ChunkSaveService::restore_lifecycle(Chunk& chunk) const noexcept {
  using ws::world::ChunkLifecycle;
  if (chunk.state.lifecycle != ChunkLifecycle::kSaving) return;
  if (chunk.mesh_dirty_sections != 0 || chunk.meshing_sections != 0) {
    (void)ws::world::transition(chunk.state.lifecycle, ChunkLifecycle::kDirty);
  } else {
    (void)ws::world::transition(chunk.state.lifecycle,
                                ChunkLifecycle::kResident);
  }
}

void ChunkSaveService::integrate(World& world, std::size_t max_completions) {
  std::size_t integrated = 0;
  while (!completed_.empty() && integrated < max_completions) {
    Completion completion = std::move(completed_.front());
    completed_.pop_front();
    ++integrated;

    Chunk* chunk = world.find_chunk(completion.coord.x, completion.coord.z);
    if (chunk == nullptr) {
      ++stale_completions_;
      continue;
    }
    restore_lifecycle(*chunk);
    if (completion.error) {
      ++failed_chunks_;
      chunk->state.mark_dirty(ws::world::DirtyFlag::kSave);
      note_error(*completion.error);
      retry_waiting_ = true;
      flush_requested_ = false;
      continue;
    }
    // The eviction guard should make a missing/older incarnation impossible.
    // Keep the check explicit: a stale disk answer must never acknowledge a
    // freshly loaded chunk or a newer durable revision.
    if (chunk->edit_revision < completion.revision ||
        chunk->saved_revision >= completion.revision) {
      ++stale_completions_;
      continue;
    }
    complete_chunk_save(*chunk, completion.revision);
    ++saved_chunks_;
  }
}

void ChunkSaveService::finish_session_result() {
  if (!session_result_ready_ || !completed_.empty()) return;
  if (session_succeeded_) {
    ++session_commits_;
  } else {
    session_needs_commit_ = true;
    retry_waiting_ = true;
    flush_requested_ = false;
    if (session_error_) note_error(*session_error_);
  }
  session_result_ready_ = false;
  session_succeeded_ = false;
  session_error_.reset();
}

void ChunkSaveService::submit_batch(World& world,
                                    std::size_t max_snapshots,
                                    const SessionSnapshot& session) {
  Batch batch;
  batch.session = session;
  active_session_ = session;
  if (!config_.manifest_path.empty()) {
    record_file_and_temp(batch.manifest_files, "session.json");
    const auto recovery_files = recovery();
    record_file_and_temp(batch.manifest_files,
                         world_relative_path(world_root_,
                                             recovery_files.autosave_path()));
    record_file_and_temp(batch.manifest_files,
                         world_relative_path(world_root_,
                                             recovery_files.marker_path()));
  }
  batch.snapshots.reserve(max_snapshots);
  active_.clear();
  active_.reserve(max_snapshots);

  world.for_each_chunk([&](int cx, int cz) {
    if (batch.snapshots.size() >= max_snapshots) return;
    Chunk* chunk = world.find_chunk(cx, cz);
    if (chunk == nullptr ||
        !chunk->state.is_dirty(ws::world::DirtyFlag::kSave)) {
      return;
    }

    const std::uint64_t revision = chunk->edit_revision;
    batch.snapshots.push_back(Snapshot{chunk->coord, revision, *chunk});
    active_.push_back(Completion{chunk->coord, revision, {}});
    if (!config_.manifest_path.empty()) {
      record_file_and_temp(
          batch.manifest_files,
          "regions/" + region_filename(region_location(chunk->coord).region));
    }

    // Saving is a real lifecycle only where the generic edge table permits it.
    // A meshing column remains meshing; its kSave flag still prevents eviction
    // and the immutable copy makes concurrent CPU meshing safe.
    using ws::world::ChunkLifecycle;
    if (chunk->state.lifecycle == ChunkLifecycle::kDirty ||
        chunk->state.lifecycle == ChunkLifecycle::kReadyToUpload) {
      (void)ws::world::transition(chunk->state.lifecycle,
                                  ChunkLifecycle::kSaving);
    }
  });

  queued_snapshots_ = batch.snapshots.size();
  cycle_active_ = true;
  session_needs_commit_ = false;
  retry_waiting_ = false;
  session_result_ready_ = false;
  session_succeeded_ = false;
  session_error_.reset();
  elapsed_seconds_ = 0.0f;
  ++batches_;
  batch_job_ = jobs_.submit<BatchResult>(
      [this, batch = std::move(batch)](ws::jobs::JobContext& context) {
        return run_batch(batch, context.token());
      });
}

void ChunkSaveService::submit_finish() {
  finish_job_ = jobs_.submit<int>(
      [this](ws::jobs::JobContext& context) {
        return run_finish(context.token());
      });
}

void ChunkSaveService::note_error(const ws::core::Error& error) {
  if (!last_error_) last_error_ = error;
}

bool ChunkSaveService::has_unsaved(const World& world) const {
  bool unsaved = false;
  world.for_each_chunk([&](int cx, int cz) {
    const Chunk* chunk = world.find_chunk(cx, cz);
    if (chunk != nullptr &&
        (chunk->state.is_dirty(ws::world::DirtyFlag::kSave) ||
         chunk->state.lifecycle == ws::world::ChunkLifecycle::kSaving)) {
      unsaved = true;
    }
  });
  return unsaved;
}

bool ChunkSaveService::idle() const noexcept {
  return !batch_job_ && !finish_job_ && queued_snapshots_ == 0 &&
         completed_.empty() && !session_result_ready_;
}

ws::core::Status ChunkSaveService::first_error() const {
  if (last_error_) {
    return ws::core::unexpected<ws::core::Error>(*last_error_);
  }
  return ws::core::fail(1, "voxel.save", "save did not complete");
}

void ChunkSaveService::update(World& world, float elapsed_seconds,
                              const SessionSnapshot& session) {
  collect_finish();
  collect_batch();
  integrate(world, config_.max_completions_per_update);
  finish_session_result();
  // A pending or rejected initial load must never be overwritten by a default
  // session. The owner adopts a successful load before enabling this path.
  if (session_load_job_ || session_load_rejected_ || !idle()) return;

  elapsed_seconds_ += std::max(0.0f, elapsed_seconds);
  const bool due = config_.autosave_seconds > 0.0f &&
                   elapsed_seconds_ >= config_.autosave_seconds;
  if (retry_waiting_) {
    if (!flush_requested_ && !due) return;
    retry_waiting_ = false;
    elapsed_seconds_ = 0.0f;
  }

  if (flush_requested_ && !cycle_active_) {
    cycle_active_ = true;
    session_needs_commit_ = true;
  }
  if (!cycle_active_) {
    // Pose/time advance with clean chunks, so every interval commits a complete
    // fresh session. The immutable copy still happens only at submission.
    if (!due) return;
    cycle_active_ = true;
    session_needs_commit_ = true;
  }

  if (has_unsaved(world) || session_needs_commit_) {
    submit_batch(world, config_.max_queued_snapshots, session);
  } else {
    submit_finish();
  }
}

void ChunkSaveService::update(World& world, float elapsed_seconds) {
  update(world, elapsed_seconds, default_session_snapshot(identity_));
}

void ChunkSaveService::request_flush() {
  flush_requested_ = true;
  retry_waiting_ = false;
  session_needs_commit_ = true;
}

ws::core::Status ChunkSaveService::flush(World& world,
                                         const SessionSnapshot& session) {
  if (session_load_job_) {
    return ws::core::fail(1, "voxel.save",
                          "cannot flush before the initial session load is adopted");
  }
  if (session_load_rejected_) {
    if (session_load_error_) {
      return ws::core::unexpected<ws::core::Error>(*session_load_error_);
    }
    return ws::core::fail(1, "voxel.save", "initial session load was rejected");
  }
  // Reuse an active commit of the identical snapshot. A changed final snapshot
  // still forces a fresh batch after the older one drains; failures always retry.
  if (!cycle_active_ || retry_waiting_ || !active_session_ ||
      !same_session(*active_session_, session)) {
    request_flush();
  }
  update(world, 0.0f, session);  // an idle explicit flush starts its own cycle
  for (;;) {
    collect_finish();
    collect_batch();
    integrate(world, completed_.size());
    finish_session_result();

    if (batch_job_) {
      (void)batch_job_.wait();
      continue;
    }
    if (finish_job_) {
      (void)finish_job_.wait();
      continue;
    }
    if (retry_waiting_) return first_error();
    if (!cycle_active_) return {};

    if (has_unsaved(world) || session_needs_commit_) {
      submit_batch(world, config_.max_queued_snapshots, session);
    } else {
      submit_finish();
    }
  }
}

ws::core::Status ChunkSaveService::flush(World& world) {
  return flush(world, default_session_snapshot(identity_));
}

void ChunkSaveService::cancel() noexcept {
  jobs_.request_cancel_all();
}

void ChunkSaveService::join(World& world) {
  if (batch_job_) (void)batch_job_.wait();
  if (finish_job_) (void)finish_job_.wait();
  collect_finish();
  collect_batch();
  integrate(world, completed_.size());
  finish_session_result();
  flush_requested_ = false;
  if (cycle_active_) retry_waiting_ = true;
}

ChunkSaveService::Stats ChunkSaveService::stats() const noexcept {
  Stats stats;
  stats.queued_snapshots = queued_snapshots_;
  stats.completed_results = completed_.size();
  stats.batches = batches_;
  stats.saved_chunks = saved_chunks_;
  stats.failed_chunks = failed_chunks_;
  stats.stale_completions = stale_completions_;
  stats.session_commits = session_commits_;
  stats.recovery_finishes = recovery_finishes_;
  stats.batch_active = static_cast<bool>(batch_job_) ||
                       static_cast<bool>(finish_job_);
  stats.retry_waiting = retry_waiting_;
  return stats;
}

std::optional<ws::core::Error> ChunkSaveService::take_error() {
  auto error = std::move(last_error_);
  last_error_.reset();
  return error;
}

std::optional<ChunkSaveService::RecoveryNotice>
ChunkSaveService::take_recovery_notice() {
  std::scoped_lock lock{recovery_notice_mutex_};
  auto notice = std::move(recovery_notice_);
  recovery_notice_.reset();
  return notice;
}

}  // namespace voxel::persistence
