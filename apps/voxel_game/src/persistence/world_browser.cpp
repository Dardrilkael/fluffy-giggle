#include "persistence/world_browser.hpp"

#include <algorithm>
#include <chrono>
#include <thread>
#include <utility>

#include <ws/settings/errors.hpp>

#include "localization.hpp"
#include "persistence/world_paths.hpp"

namespace voxel::persistence {
namespace {

[[nodiscard]] ws::core::unexpected<ws::core::Error> invalid(
    std::string message) {
  return ws::settings::fail(ws::settings::SettingsError::invalid_argument,
                            std::move(message));
}

[[nodiscard]] std::int64_t wall_clock_seconds() {
  return std::chrono::duration_cast<std::chrono::seconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

}  // namespace

WorldBrowser::WorldBrowser(ws::settings::FileSystem& files,
                           std::string save_root,
                           ws::platform::MessageBoxes& message_boxes,
                           Config config)
    : files_(files),
      save_root_(std::move(save_root)),
      message_boxes_(message_boxes),
      config_(std::move(config)),
      status_(text::get(strings::Id::browser_loading)) {
  if (!config_.ensure_directory) {
    config_.ensure_directory = [](std::string_view path) {
      return ws::platform::ensure_directory(path);
    };
  }
  if (!config_.clock) config_.clock = wall_clock_seconds;
  if (!config_.make_id) config_.make_id = make_world_id;
}

WorldBrowser::~WorldBrowser() { jobs_.wait_all(); }

ws::core::Status WorldBrowser::reload() { return submit({}); }

ws::core::Status WorldBrowser::create(std::string name,
                                      WorldIdentity identity) {
  return submit({OperationKind::create, 0, std::move(name), identity});
}

ws::core::Status WorldBrowser::import_legacy(std::string name,
                                             WorldIdentity identity) {
  return submit({OperationKind::import_legacy, 0, std::move(name), identity});
}

ws::core::Status WorldBrowser::rename(WorldId id, std::string name) {
  return submit({OperationKind::rename, id, std::move(name), {}});
}

ws::core::Status WorldBrowser::request_delete(WorldId id) {
  return submit({OperationKind::remove, id, {}, {}});
}

ws::core::Status WorldBrowser::mark_played(WorldId id) {
  return submit({OperationKind::mark_played, id, {}, {}});
}

ws::core::Status WorldBrowser::select(WorldId id) {
  if (busy()) return invalid("world browser: an operation is already active");
  if (find(id) == nullptr) return invalid("world browser: world ID is not listed");
  selected_id_ = id;
  return {};
}

ws::core::Status WorldBrowser::submit(Operation operation) {
  if (busy()) return invalid("world browser: an operation is already active");
  status_ = text::get(operation.kind == OperationKind::remove
                          ? strings::Id::browser_waiting_delete
                          : strings::Id::browser_updating);
  last_succeeded_ = false;
  const strings::Locale locale = strings::get_locale();
  job_ = jobs_.submit<Completion>(
      [this, operation = std::move(operation), locale](ws::jobs::JobContext&) {
        auto completed = run(operation, locale);
        if (!completed) {
          const auto& error = completed.error();
          return ws::core::Result<Completion>(ws::core::fail(
              error.code, error.category,
              text::format(locale, strings::Id::browser_failed_format,
                           error.message.c_str())));
        }
        return completed;
      });
  return {};
}

ws::core::Result<WorldBrowser::Completion> WorldBrowser::run(
    Operation operation, strings::Locale locale) {
  if (operation.kind == OperationKind::create ||
      operation.kind == OperationKind::import_legacy) {
    WS_TRY(config_.ensure_directory(save_root_));
  }
  WorldCatalog catalog{files_, save_root_};
  WS_TRY(catalog.load());

  const WorldId previous_selection = selected_id_;
  Completion completion;
  completion.selected_id = previous_selection;
  switch (operation.kind) {
    case OperationKind::reload:
      completion.status = text::get(locale, strings::Id::browser_loaded);
      break;
    case OperationKind::create:
    case OperationKind::import_legacy: {
      const bool legacy = operation.kind == OperationKind::import_legacy;
      const std::string legacy_path = legacy_world_directory(operation.identity.seed);
      const std::string legacy_root = save_root_.empty()
          ? legacy_path
          : save_root_ + "/" + legacy_path;
      if (legacy && !files_.exists(legacy_root + "/session.json")) {
        return invalid("world import: no session exists for the selected seed");
      }
      const WorldId id = config_.make_id();
      auto created = catalog.create(
          operation.name, operation.identity, config_.clock(), id,
          legacy ? legacy_path : std::string{});
      if (!created) {
        return ws::core::unexpected<ws::core::Error>(created.error());
      }
      completion.selected_id = id;
      completion.status = text::get(
          locale, legacy ? strings::Id::browser_imported
                         : strings::Id::browser_created);
      break;
    }
    case OperationKind::rename:
      WS_TRY(catalog.rename(operation.id, operation.name));
      completion.status = text::get(locale, strings::Id::browser_renamed);
      break;
    case OperationKind::remove: {
      const WorldEntry* entry = catalog.find(operation.id);
      if (entry == nullptr) return invalid("world delete: world ID is not listed");
      auto answer = message_boxes_.ask(ws::platform::MessageBoxRequest{
          ws::platform::MessageBoxKind::warning,
          ws::platform::MessageBoxButtons::yes_no,
          text::get(locale, strings::Id::browser_delete_title),
          text::format(locale, strings::Id::browser_delete_format,
                       entry->name.c_str())});
      if (!answer) {
        return ws::core::unexpected<ws::core::Error>(answer.error());
      }
      if (*answer != ws::platform::MessageBoxChoice::yes) {
        completion.status =
            text::get(locale, strings::Id::browser_delete_cancelled);
        break;
      }
      WS_TRY(catalog.remove(operation.id));
      completion.status = text::get(locale, strings::Id::browser_deleted);
      break;
    }
    case OperationKind::mark_played:
      WS_TRY(catalog.mark_played(operation.id, config_.clock()));
      completion.status = text::get(locale, strings::Id::browser_selected);
      break;
  }
  completion.worlds = catalog.worlds();
  return completion;
}

void WorldBrowser::poll() {
  if (!job_ || (job_.state() != ws::jobs::JobState::done &&
                job_.state() != ws::jobs::JobState::failed &&
                job_.state() != ws::jobs::JobState::cancelled)) {
    return;
  }
  auto completed = job_.take();
  job_ = {};
  ++revision_;
  if (!completed) {
    last_succeeded_ = false;
    status_ = completed.error().message;
    return;
  }
  worlds_ = std::move(completed->worlds);
  selected_id_ = completed->selected_id;
  if (find(selected_id_) == nullptr) {
    selected_id_ = worlds_.empty() ? 0 : worlds_.front().id;
  }
  status_ = std::move(completed->status);
  last_succeeded_ = true;
}

void WorldBrowser::wait_idle() {
  if (job_) (void)job_.wait();
  poll();
}

const WorldEntry* WorldBrowser::find(WorldId id) const noexcept {
  const auto found = std::find_if(
      worlds_.begin(), worlds_.end(),
      [id](const WorldEntry& entry) { return entry.id == id; });
  return found == worlds_.end() ? nullptr : &*found;
}

const WorldEntry* WorldBrowser::selected() const noexcept {
  return find(selected_id_);
}

}  // namespace voxel::persistence
