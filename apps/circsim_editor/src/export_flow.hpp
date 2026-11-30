#pragma once

// The export picker's owner-thread half. The app snapshots the bytes and
// identity before a worker opens the native picker; finish_export revalidates
// that identity on the marshal thread before the one filesystem write.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include <ws/core/result.hpp>
#include <ws/platform/dialogs.hpp>
#include <ws/settings/filesystem.hpp>

namespace editor {

struct ExportContext {
    static constexpr std::size_t kWholeRun = static_cast<std::size_t>(-1);

    std::uint64_t document_serial = 0;
    bool results = false;
    std::uint64_t run_id = 0;  // retained across invalidation; never reused
    // kWholeRun for run-wide CSV/JSON and schematic PNG; a table CSV/plot PNG
    // additionally requires the selected table to remain unchanged.
    std::size_t table = kWholeRun;
};

struct ExportRequest {
    ExportContext context;
    std::string body;
    std::string default_path;
    std::string success_label;
    ws::platform::FileDialogOptions dialog;
};

enum class ExportDisposition { written, dismissed, stale };

struct ExportDelivery {
    ExportDisposition disposition = ExportDisposition::dismissed;
    std::string path;  // the actual destination when disposition == written
};

// Preserve the old deterministic destination as the save dialog's suggestion.
// The fallback names differ for untitled result and schematic exports.
[[nodiscard]] std::string export_stem(std::string document_path,
                                      std::string_view untitled_fallback);

[[nodiscard]] ExportRequest make_export_request(
    ExportContext context, std::string body, std::string default_path,
    std::string title, std::string filter_name, std::string extension,
    std::string success_label);

// The document serial always has to match. Result exports additionally require
// a live result with the same delivery id; scoped exports require its table.
[[nodiscard]] bool export_context_matches(const ExportContext& captured,
                                          const ExportContext& current);

// Dismissal and staleness are normal, write-free answers. Picker and write
// failures stay in the Result error channel for the app's existing error toast.
[[nodiscard]] ws::core::Result<ExportDelivery> finish_export(
    ws::settings::FileSystem& fs, const ExportRequest& request,
    const ExportContext& current,
    const ws::core::Result<std::optional<std::string>>& picked);

// With no usable dialog service the historical destination is still the
// destination. This is also the non-desktop UnavailableFileDialogs fallback.
[[nodiscard]] ws::core::Result<ExportDelivery> write_export_fallback(
    ws::settings::FileSystem& fs, const ExportRequest& request,
    const ExportContext& current);

}  // namespace editor
