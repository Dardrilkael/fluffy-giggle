// The export destination/context gate: scripted FakeFileDialogs answers and a
// filesystem fake, with no native dialog or render thread involved.
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "../src/export_flow.hpp"

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include <ws/settings/errors.hpp>

namespace {

struct MemoryFs final : ws::settings::FileSystem {
    std::map<std::string, std::string, std::less<>> files;
    int writes = 0;
    bool fail_write = false;

    ws::core::Result<std::string> read(std::string_view path) const override {
        const auto found = files.find(path);
        if (found == files.end()) {
            return ws::settings::fail(ws::settings::SettingsError::io_failed,
                                      "missing fake file");
        }
        return found->second;
    }

    ws::core::Status write(std::string_view path,
                           std::string_view bytes) override {
        if (fail_write) {
            return ws::settings::fail(ws::settings::SettingsError::io_failed,
                                      "scripted write failure");
        }
        ++writes;
        files.insert_or_assign(std::string(path), std::string(bytes));
        return {};
    }

    ws::core::Status rename(std::string_view from,
                            std::string_view to) override {
        const auto found = files.find(from);
        if (found == files.end()) {
            return ws::settings::fail(ws::settings::SettingsError::io_failed,
                                      "missing fake rename source");
        }
        std::string bytes = std::move(found->second);
        files.erase(found);
        files.insert_or_assign(std::string(to), std::move(bytes));
        return {};
    }

    bool remove(std::string_view path) override {
        files.erase(std::string(path));
        return true;
    }

    bool exists(std::string_view path) const override {
        return files.find(path) != files.end();
    }
};

editor::ExportRequest request(std::size_t table = 2) {
    editor::ExportContext context;
    context.document_serial = 41;
    context.results = true;
    context.run_id = 7;
    context.table = table;
    return editor::make_export_request(
        context, "snapshot bytes", "circuits/filter-3.csv", "export table CSV",
        "CSV files", "csv", "Table");
}

}  // namespace

TEST_CASE("export stems preserve the deterministic suggestion and fallback") {
    using editor::export_stem;
    CHECK(export_stem("circuits/filter.csim", "circsim-results") ==
          "circuits/filter");
    CHECK(export_stem("C:\\work\\filter.csim", "circsim-results") ==
          "C:\\work\\filter");
    CHECK(export_stem("", "circsim-results") == "circsim-results");
    CHECK(export_stem("circuits/.csim", "circsim-results") ==
          "circsim-results");
    CHECK(export_stem("circuits.v1/filter", "circsim-results") ==
          "circuits.v1/filter");
    CHECK(export_stem(".csim", "circsim-schematic") == "circsim-schematic");
}

TEST_CASE("save options carry the suggested path and selected format filter") {
    const editor::ExportRequest csv = request();
    REQUIRE(csv.dialog.filters.size() == 1u);
    CHECK(csv.dialog.title == "export table CSV");
    CHECK(csv.dialog.default_path == "circuits/filter-3.csv");
    CHECK(csv.dialog.filters[0].name == "CSV files");
    CHECK(csv.dialog.filters[0].pattern == "*.csv");

    editor::ExportContext schematic;
    schematic.document_serial = 41;
    const editor::ExportRequest png = editor::make_export_request(
        schematic, "png", "filter.png", "export schematic PNG", "PNG images",
        "png", "Schematic");
    REQUIRE(png.dialog.filters.size() == 1u);
    CHECK(png.dialog.filters[0].pattern == "*.png");
    CHECK(png.dialog.default_path == "filter.png");
}

TEST_CASE("a picked destination writes the bytes snapshotted before picking") {
    MemoryFs fs;
    ws::platform::FakeFileDialogs dialogs;
    dialogs.save_queue.push_back("chosen/elsewhere.csv");
    const editor::ExportRequest req = request();

    const auto picked = dialogs.save_file(req.dialog);
    REQUIRE(picked.has_value());
    const auto delivered = editor::finish_export(fs, req, req.context, picked);
    REQUIRE(delivered.has_value());
    CHECK(delivered->disposition == editor::ExportDisposition::written);
    CHECK(delivered->path == "chosen/elsewhere.csv");
    REQUIRE(fs.files.count("chosen/elsewhere.csv") == 1u);
    CHECK(fs.files.at("chosen/elsewhere.csv") == "snapshot bytes");
    CHECK(fs.files.count(req.default_path) == 0u);
    REQUIRE(dialogs.save_calls.size() == 1u);
    CHECK(dialogs.save_calls[0].default_path == req.default_path);
}

TEST_CASE("dismissal writes nothing and is not an error") {
    MemoryFs fs;
    ws::platform::FakeFileDialogs dialogs;  // an empty queue means dismissed
    const editor::ExportRequest req = request();
    const auto delivered = editor::finish_export(
        fs, req, req.context, dialogs.save_file(req.dialog));
    REQUIRE(delivered.has_value());
    CHECK(delivered->disposition == editor::ExportDisposition::dismissed);
    CHECK(fs.writes == 0);
    CHECK(fs.files.empty());
}

TEST_CASE("a document switch or failed/newer result rejects the completion") {
    const editor::ExportRequest req = request();
    const std::optional<std::string> picked{"chosen.csv"};

    SUBCASE("another document") {
        MemoryFs fs;
        editor::ExportContext current = req.context;
        ++current.document_serial;
        const auto delivered = editor::finish_export(fs, req, current, picked);
        REQUIRE(delivered.has_value());
        CHECK(delivered->disposition == editor::ExportDisposition::stale);
        CHECK(fs.writes == 0);
    }
    SUBCASE("closed document") {
        MemoryFs fs;
        const auto delivered = editor::finish_export(fs, req, {}, picked);
        REQUIRE(delivered.has_value());
        CHECK(delivered->disposition == editor::ExportDisposition::stale);
        CHECK(fs.writes == 0);
    }
    SUBCASE("invalidated results") {
        MemoryFs fs;
        editor::ExportContext current = req.context;
        current.results = false;
        current.run_id = 0;
        const auto delivered = editor::finish_export(fs, req, current, picked);
        REQUIRE(delivered.has_value());
        CHECK(delivered->disposition == editor::ExportDisposition::stale);
        CHECK(fs.writes == 0);
    }
    SUBCASE("new delivery") {
        MemoryFs fs;
        editor::ExportContext current = req.context;
        ++current.run_id;
        const auto delivered = editor::finish_export(fs, req, current, picked);
        REQUIRE(delivered.has_value());
        CHECK(delivered->disposition == editor::ExportDisposition::stale);
        CHECK(fs.writes == 0);
    }
    SUBCASE("another shown table") {
        MemoryFs fs;
        editor::ExportContext current = req.context;
        ++current.table;
        const auto delivered = editor::finish_export(fs, req, current, picked);
        REQUIRE(delivered.has_value());
        CHECK(delivered->disposition == editor::ExportDisposition::stale);
        CHECK(fs.writes == 0);
    }
}

TEST_CASE("whole-run exports allow a table switch but not a newer run") {
    MemoryFs fs;
    editor::ExportRequest req = request(editor::ExportContext::kWholeRun);
    editor::ExportContext current = req.context;
    current.table = 5;
    const auto delivered = editor::finish_export(
        fs, req, current, std::optional<std::string>{"run.csv"});
    REQUIRE(delivered.has_value());
    CHECK(delivered->disposition == editor::ExportDisposition::written);
    CHECK(fs.files.at("run.csv") == "snapshot bytes");

    ++current.run_id;
    const auto stale = editor::finish_export(
        fs, req, current, std::optional<std::string>{"wrong.csv"});
    REQUIRE(stale.has_value());
    CHECK(stale->disposition == editor::ExportDisposition::stale);
    CHECK(fs.files.count("wrong.csv") == 0u);
}

TEST_CASE("schematic captures ignore results but never a document switch") {
    MemoryFs fs;
    editor::ExportContext captured;
    captured.document_serial = 9;
    editor::ExportRequest req = editor::make_export_request(
        captured, "png bytes", "schematic.png", "export schematic PNG",
        "PNG images", "png", "Schematic");
    editor::ExportContext current = captured;
    current.results = true;
    current.run_id = 100;
    current.table = 3;
    const auto delivered = editor::finish_export(
        fs, req, current, std::optional<std::string>{"picture.png"});
    REQUIRE(delivered.has_value());
    CHECK(delivered->disposition == editor::ExportDisposition::written);

    ++current.document_serial;
    const auto stale = editor::finish_export(
        fs, req, current, std::optional<std::string>{"wrong.png"});
    REQUIRE(stale.has_value());
    CHECK(stale->disposition == editor::ExportDisposition::stale);
    CHECK(fs.files.count("wrong.png") == 0u);
}

TEST_CASE("picker and write failures remain errors without fake success") {
    const editor::ExportRequest req = request();
    SUBCASE("picker unavailable") {
        MemoryFs fs;
        ws::platform::UnavailableFileDialogs dialogs;
        const auto delivered = editor::finish_export(
            fs, req, req.context, dialogs.save_file(req.dialog));
        REQUIRE_FALSE(delivered.has_value());
        CHECK(std::string_view(delivered.error().category) == "platform");
        CHECK(fs.writes == 0);
    }
    SUBCASE("destination write failed") {
        MemoryFs fs;
        fs.fail_write = true;
        const auto delivered = editor::finish_export(
            fs, req, req.context, std::optional<std::string>{"chosen.csv"});
        REQUIRE_FALSE(delivered.has_value());
        CHECK(delivered.error().message == "scripted write failure");
        CHECK(fs.files.empty());
    }
}

TEST_CASE("the no-dialog fallback retains the deterministic destination") {
    MemoryFs fs;
    const editor::ExportRequest req = request();
    const auto delivered =
        editor::write_export_fallback(fs, req, req.context);
    REQUIRE(delivered.has_value());
    CHECK(delivered->disposition == editor::ExportDisposition::written);
    CHECK(delivered->path == req.default_path);
    CHECK(fs.files.at(req.default_path) == "snapshot bytes");
}
