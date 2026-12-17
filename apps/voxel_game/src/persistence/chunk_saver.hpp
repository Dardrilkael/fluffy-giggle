// T3.4: immutable owner-thread snapshots, one dedicated disk worker and
// recovery-marker commit ordering. No FileSystem or Autosave call runs in the
// frame loop; World mutation and revision acknowledgement return here.
#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include <ws/jobs/job_system.hpp>
#include <ws/platform/autosave.hpp>

#include "persistence/saved_chunk_source.hpp"
#include "persistence/session_snapshot.hpp"

namespace voxel::persistence {

class ChunkSaveService {
 public:
  struct Config {
    // Zero disables periodic saves; request_flush/flush still save explicitly.
    float autosave_seconds = 5.0f;
    // One submitted batch owns at most this many immutable chunk copies.
    std::size_t max_queued_snapshots = 8;
    // Independent owner-integration budget, including failed/stale completions.
    std::size_t max_completions_per_update = 2;
    // Production defaults to ws::platform::ensure_directory. Tests inject a
    // lexical/fake-directory operation and a deterministic recovery clock.
    ws::platform::Autosave::DirEnsurer ensure_directory{};
    ws::platform::Autosave::Clock recovery_clock{};
    // Empty keeps the pre-T3.7 seed-derived compatibility location. Production
    // supplies the manifest entry's path and ID; only the disk worker updates
    // that manifest's file inventory, never a shared owner-thread catalog.
    std::string world_root;
    std::string manifest_path;
    std::uint64_t world_id = 0;
  };

  struct Stats {
    std::size_t queued_snapshots = 0;
    std::size_t completed_results = 0;
    std::uint64_t batches = 0;
    std::uint64_t saved_chunks = 0;
    std::uint64_t failed_chunks = 0;
    std::uint64_t stale_completions = 0;
    std::uint64_t session_commits = 0;
    std::uint64_t recovery_finishes = 0;
    bool batch_active = false;
    bool retry_waiting = false;
  };

  struct RecoveryNotice {
    ws::world::ChunkCoord coord{};
    std::size_t recovered_chunks = 0;
    std::string quarantine_path;
    std::string reason;
  };

  ChunkSaveService(ws::settings::FileSystem& files, WorldIdentity identity,
                   Config config);
  ChunkSaveService(ws::settings::FileSystem& files, WorldIdentity identity);
  ~ChunkSaveService();

  ChunkSaveService(const ChunkSaveService&) = delete;
  ChunkSaveService& operator=(const ChunkSaveService&) = delete;

  struct SessionLoad {
    bool found = false;
    SessionSnapshot snapshot{};
  };

  // Initial session reads join the same one-thread disk queue as saves. The
  // owner polls take_session_load; no live game object crosses to the worker.
  void request_session_load();
  [[nodiscard]] std::optional<ws::core::Result<SessionLoad>>
  take_session_load();

  // One nonblocking owner-thread pass. elapsed_seconds uses the real frame
  // clock, not the simulation's clamped physics step. The complete session is
  // copied only when a batch is submitted. The compatibility overload saves a
  // default v2 document for pre-T3.6 headless users.
  void update(World& world, float elapsed_seconds,
              const SessionSnapshot& session);
  void update(World& world, float elapsed_seconds);
  // Pause and other explicit save points request a full drain over later
  // updates without blocking the frame. A request during an older active batch
  // forces a fresh session batch even when every chunk is clean.
  void request_flush();
  // Orderly exit: wait for the dedicated worker, save every remaining dirty
  // chunk, commit the supplied final session and finish recovery. The first
  // failure is returned; old saves and unsaved revisions remain intact.
  [[nodiscard]] ws::core::Status flush(World& world,
                                       const SessionSnapshot& session);
  [[nodiscard]] ws::core::Status flush(World& world);

  // Called by a SavedChunkSource on a streamer worker after generation. The
  // disk operation joins this service's one-thread pool; polling its distinct
  // handle avoids the prohibited JobHandle::wait() from inside another job.
  // The streamer result cannot be adopted until this returns the owned chunk
  // reloaded by the disk worker after its durable commit.
  [[nodiscard]] ws::core::Result<Chunk> recover_corrupt_chunk(
      Chunk replacement, ws::core::Error damaged_error);

  // Cancellation is tested separately from an orderly flush. join never submits
  // replacement work and restores any kSaving lifecycle it can still reach.
  void cancel() noexcept;
  void join(World& world);

  [[nodiscard]] Stats stats() const noexcept;
  [[nodiscard]] std::optional<ws::core::Error> take_error();
  // Owner-thread drain. Incidents coalesce into one bounded record; the count
  // grows while the first incident retains its path and human-readable reason.
  [[nodiscard]] std::optional<RecoveryNotice> take_recovery_notice();
  [[nodiscard]] unsigned disk_thread_count() const noexcept {
    return jobs_.thread_count();
  }

 private:
  struct Snapshot {
    ws::world::ChunkCoord coord{};
    std::uint64_t revision = 0;
    Chunk chunk;
  };
  struct Batch {
    std::vector<Snapshot> snapshots;
    SessionSnapshot session;
    std::vector<std::string> manifest_files;
  };
  struct ChunkOutcome {
    ws::world::ChunkCoord coord{};
    std::uint64_t revision = 0;
    std::optional<ws::core::Error> error;
  };
  struct BatchResult {
    std::vector<ChunkOutcome> chunks;
    bool session_committed = false;
    std::optional<ws::core::Error> session_error;
  };
  struct Completion {
    ws::world::ChunkCoord coord{};
    std::uint64_t revision = 0;
    std::optional<ws::core::Error> error;
  };

  [[nodiscard]] ws::core::Result<BatchResult> run_batch(
      const Batch& batch, const ws::jobs::CancelToken& cancel);
  [[nodiscard]] ws::core::Result<int> run_finish(
      const ws::jobs::CancelToken& cancel);
  [[nodiscard]] ws::platform::Autosave recovery() const;

  void collect_batch();
  void collect_finish();
  void integrate(World& world, std::size_t max_completions);
  void finish_session_result();
  void submit_batch(World& world, std::size_t max_snapshots,
                    const SessionSnapshot& session);
  void submit_finish();
  void restore_lifecycle(Chunk& chunk) const noexcept;
  void note_error(const ws::core::Error& error);
  [[nodiscard]] bool has_unsaved(const World& world) const;
  [[nodiscard]] bool idle() const noexcept;
  [[nodiscard]] ws::core::Status first_error() const;

  ws::settings::FileSystem& files_;
  WorldIdentity identity_{};
  Config config_{};
  std::string world_root_;
  SavedChunkSource source_;
  std::string session_path_;
  std::string recovery_root_;
  ws::jobs::JobSystem jobs_{1};

  ws::jobs::JobHandle<SessionLoad> session_load_job_{};
  bool session_load_requested_ = false;
  bool session_load_rejected_ = false;
  std::optional<ws::core::Error> session_load_error_{};
  std::optional<SessionSnapshot> active_session_{};
  ws::jobs::JobHandle<BatchResult> batch_job_{};
  ws::jobs::JobHandle<int> finish_job_{};
  std::size_t queued_snapshots_ = 0;
  std::vector<Completion> active_{};
  std::deque<Completion> completed_{};
  bool session_result_ready_ = false;
  bool session_succeeded_ = false;
  std::optional<ws::core::Error> session_error_{};

  float elapsed_seconds_ = 0.0f;
  bool flush_requested_ = false;
  bool cycle_active_ = false;
  bool session_needs_commit_ = false;
  bool retry_waiting_ = false;
  std::optional<ws::core::Error> last_error_{};

  std::uint64_t batches_ = 0;
  std::uint64_t saved_chunks_ = 0;
  std::uint64_t failed_chunks_ = 0;
  std::uint64_t stale_completions_ = 0;
  std::uint64_t session_commits_ = 0;
  std::uint64_t recovery_finishes_ = 0;

  mutable std::mutex recovery_notice_mutex_;
  std::optional<RecoveryNotice> recovery_notice_;
};

}  // namespace voxel::persistence
