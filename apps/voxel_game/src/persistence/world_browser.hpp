// T3.7: owner-thread world selection over a one-thread catalog/dialog worker.
// Completed manifests are owned snapshots; no catalog or native modal call runs
// on the render thread. The active ChunkSaveService is constructed only after
// mark_played completes, so the two workers never write the manifest together.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include <ws/jobs/job_system.hpp>
#include <ws/platform/autosave.hpp>
#include <ws/platform/locations.hpp>
#include <ws/platform/messagebox.hpp>

#include "persistence/world_manifest.hpp"

namespace voxel::persistence {

class WorldBrowser {
 public:
  struct Config {
    ws::platform::Autosave::DirEnsurer ensure_directory{};
    std::function<std::int64_t()> clock{};
    std::function<WorldId()> make_id{};
  };

  WorldBrowser(ws::settings::FileSystem& files, std::string save_root,
               ws::platform::MessageBoxes& message_boxes, Config config);
  WorldBrowser(ws::settings::FileSystem& files, std::string save_root,
               ws::platform::MessageBoxes& message_boxes);
  ~WorldBrowser();

  WorldBrowser(const WorldBrowser&) = delete;
  WorldBrowser& operator=(const WorldBrowser&) = delete;

  // Requests are serialized. A busy browser rejects new work without changing
  // its visible snapshot; poll() adopts at most one completed owned result.
  [[nodiscard]] ws::core::Status reload();
  [[nodiscard]] ws::core::Status create(std::string name,
                                        WorldIdentity identity);
  // Imports without moving or rewriting the pre-T3.7 seed-derived directory.
  [[nodiscard]] ws::core::Status import_legacy(std::string name,
                                               WorldIdentity identity);
  [[nodiscard]] ws::core::Status rename(WorldId id, std::string name);
  [[nodiscard]] ws::core::Status request_delete(WorldId id);
  [[nodiscard]] ws::core::Status mark_played(WorldId id);

  [[nodiscard]] ws::core::Status select(WorldId id);
  void poll();
  void wait_idle();

  [[nodiscard]] bool busy() const noexcept { return static_cast<bool>(job_); }
  [[nodiscard]] std::uint64_t revision() const noexcept { return revision_; }
  [[nodiscard]] bool last_succeeded() const noexcept { return last_succeeded_; }
  [[nodiscard]] const std::vector<WorldEntry>& worlds() const noexcept {
    return worlds_;
  }
  [[nodiscard]] const WorldEntry* find(WorldId id) const noexcept;
  [[nodiscard]] const WorldEntry* selected() const noexcept;
  [[nodiscard]] WorldId selected_id() const noexcept { return selected_id_; }
  [[nodiscard]] const std::string& status() const noexcept { return status_; }
  [[nodiscard]] const std::string& save_root() const noexcept {
    return save_root_;
  }

 private:
  enum class OperationKind {
    reload,
    create,
    import_legacy,
    rename,
    remove,
    mark_played,
  };
  struct Operation {
    OperationKind kind = OperationKind::reload;
    WorldId id = 0;
    std::string name;
    WorldIdentity identity{};
  };
  struct Completion {
    std::vector<WorldEntry> worlds;
    WorldId selected_id = 0;
    std::string status;
  };

  [[nodiscard]] ws::core::Status submit(Operation operation);
  [[nodiscard]] ws::core::Result<Completion> run(Operation operation);

  ws::settings::FileSystem& files_;
  std::string save_root_;
  ws::platform::MessageBoxes& message_boxes_;
  Config config_;
  ws::jobs::JobSystem jobs_{1};
  ws::jobs::JobHandle<Completion> job_{};

  std::vector<WorldEntry> worlds_;
  WorldId selected_id_ = 0;
  std::string status_ = "Loading worlds...";
  std::uint64_t revision_ = 0;
  bool last_succeeded_ = false;
};

}  // namespace voxel::persistence
