#include "export_flow.hpp"

#include <utility>

namespace editor {

std::string export_stem(std::string document_path,
                        std::string_view untitled_fallback) {
    if (document_path.empty()) {
        return std::string(untitled_fallback);
    }
    const std::size_t slash = document_path.find_last_of("/\\");
    const std::size_t dot = document_path.find_last_of('.');
    if (dot != std::string::npos &&
        (slash == std::string::npos || dot > slash)) {
        document_path.resize(dot);
    }
    if (document_path.empty() ||
        (slash != std::string::npos && dot == slash + 1u)) {
        return std::string(untitled_fallback);
    }
    return document_path;
}

ExportRequest make_export_request(
    ExportContext context, std::string body, std::string default_path,
    std::string title, std::string filter_name, std::string extension,
    std::string success_label) {
    ExportRequest request;
    request.context = context;
    request.body = std::move(body);
    request.default_path = std::move(default_path);
    request.success_label = std::move(success_label);
    request.dialog.title = std::move(title);
    request.dialog.default_path = request.default_path;
    request.dialog.filters.push_back(
        {std::move(filter_name), "*." + extension});
    return request;
}

bool export_context_matches(const ExportContext& captured,
                            const ExportContext& current) {
    if (captured.document_serial == 0 ||
        captured.document_serial != current.document_serial) {
        return false;
    }
    if (!captured.results) {
        return true;
    }
    if (!current.results || captured.run_id == 0 ||
        captured.run_id != current.run_id) {
        return false;
    }
    return captured.table == ExportContext::kWholeRun ||
           captured.table == current.table;
}

ws::core::Result<ExportDelivery> finish_export(
    ws::settings::FileSystem& fs, const ExportRequest& request,
    const ExportContext& current,
    const ws::core::Result<std::optional<std::string>>& picked) {
    if (!picked.has_value()) {
        return ws::core::unexpected<ws::core::Error>(picked.error());
    }
    if (!picked->has_value()) {
        return ExportDelivery{ExportDisposition::dismissed, {}};
    }
    if (!export_context_matches(request.context, current)) {
        return ExportDelivery{ExportDisposition::stale, {}};
    }
    const std::string& path = **picked;
    const ws::core::Status written = fs.write(path, request.body);
    if (!written.has_value()) {
        return ws::core::unexpected<ws::core::Error>(written.error());
    }
    return ExportDelivery{ExportDisposition::written, path};
}

ws::core::Result<ExportDelivery> write_export_fallback(
    ws::settings::FileSystem& fs, const ExportRequest& request,
    const ExportContext& current) {
    return finish_export(fs, request, current,
                         std::optional<std::string>{request.default_path});
}

}  // namespace editor
