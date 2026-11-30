#include "model_impl.hpp"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#endif

namespace ws::ai_gen::detail {

ws::core::Result<std::vector<std::uint8_t>> read_binary_file(
    const std::filesystem::path& path, std::uintmax_t maximum_size,
    std::string_view description) {
    if (path.empty()) {
        return fail(AiGenError::invalid_argument,
                    std::string{description} + " path is empty");
    }
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        return fail(AiGenError::io_error,
                    "cannot open " + std::string{description} + ": " +
                        path.string());
    }
    std::error_code error;
    const std::uintmax_t size = std::filesystem::file_size(path, error);
    if (error) {
        return fail(AiGenError::io_error,
                    "cannot determine file size: " + error.message());
    }
    if (size > maximum_size) {
        return fail(AiGenError::invalid_model,
                    std::string{description} + " exceeds its defensive size limit");
    }
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
    if (!bytes.empty()) {
        input.read(reinterpret_cast<char*>(bytes.data()),
                   static_cast<std::streamsize>(bytes.size()));
        if (input.gcount() != static_cast<std::streamsize>(bytes.size())) {
            return fail(AiGenError::io_error,
                        "could not read the complete " + std::string{description});
        }
    }
    return bytes;
}

namespace {
std::atomic<std::uint64_t> next_temporary{0};
}  // namespace

#ifdef _WIN32

ws::core::Status atomic_write_file(const std::filesystem::path& path,
                                   std::span<const std::uint8_t> bytes) {
    if (path.empty()) {
        return fail(AiGenError::invalid_argument, "output path is empty");
    }
    HANDLE file = INVALID_HANDLE_VALUE;
    std::filesystem::path temporary;
    for (unsigned int attempt = 0; attempt < 100; ++attempt) {
        temporary = path;
        temporary += L".tmp." + std::to_wstring(GetCurrentProcessId()) + L"." +
                     std::to_wstring(next_temporary.fetch_add(1));
        file = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr,
                           CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file != INVALID_HANDLE_VALUE) break;
        const DWORD error = GetLastError();
        if (error != ERROR_FILE_EXISTS && error != ERROR_ALREADY_EXISTS) {
            return fail(AiGenError::io_error,
                        "cannot create temporary output beside " + path.string() +
                            ": Windows error " + std::to_string(error));
        }
    }
    if (file == INVALID_HANDLE_VALUE) {
        return fail(AiGenError::io_error,
                    "cannot allocate a unique temporary output name");
    }
    const auto cleanup = [&] {
        if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
        std::error_code ignored;
        std::filesystem::remove(temporary, ignored);
    };
    std::size_t position = 0;
    while (position < bytes.size()) {
        const std::size_t remaining = bytes.size() - position;
        const DWORD amount = static_cast<DWORD>(std::min<std::size_t>(
            remaining, std::numeric_limits<DWORD>::max()));
        DWORD written = 0;
        if (!WriteFile(file, bytes.data() + position, amount, &written, nullptr) ||
            written != amount) {
            const DWORD error = GetLastError();
            cleanup();
            return fail(AiGenError::io_error,
                        "failed writing checkpoint/model temporary file: " +
                            std::to_string(error));
        }
        position += written;
    }
    if (!FlushFileBuffers(file)) {
        const DWORD error = GetLastError();
        cleanup();
        return fail(AiGenError::io_error,
                    "failed flushing temporary output: " + std::to_string(error));
    }
    CloseHandle(file);
    file = INVALID_HANDLE_VALUE;
    if (!MoveFileExW(temporary.c_str(), path.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        const DWORD error = GetLastError();
        cleanup();
        return fail(AiGenError::io_error,
                    "failed replacing " + path.string() + ": Windows error " +
                        std::to_string(error));
    }
    return {};
}

#else

ws::core::Status atomic_write_file(const std::filesystem::path& path,
                                   std::span<const std::uint8_t> bytes) {
    if (path.empty()) {
        return fail(AiGenError::invalid_argument, "output path is empty");
    }
    int descriptor = -1;
    std::filesystem::path temporary;
    for (unsigned int attempt = 0; attempt < 100; ++attempt) {
        temporary = path;
        temporary += ".tmp." + std::to_string(static_cast<long long>(getpid())) +
                     "." + std::to_string(next_temporary.fetch_add(1));
        descriptor = open(temporary.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0666);
        if (descriptor >= 0) break;
        if (errno != EEXIST) {
            return fail(AiGenError::io_error,
                        "cannot create temporary output beside " + path.string() +
                            ": " + std::error_code(errno, std::generic_category())
                                .message());
        }
    }
    if (descriptor < 0) {
        return fail(AiGenError::io_error,
                    "cannot allocate a unique temporary output name");
    }
    const auto cleanup = [&] {
        if (descriptor >= 0) (void)close(descriptor);
        std::error_code ignored;
        std::filesystem::remove(temporary, ignored);
    };
    std::size_t position = 0;
    while (position < bytes.size()) {
        const ssize_t written =
            write(descriptor, bytes.data() + position, bytes.size() - position);
        if (written < 0 && errno == EINTR) continue;
        if (written <= 0) {
            const int error = errno;
            cleanup();
            return fail(AiGenError::io_error,
                        "failed writing temporary output: " +
                            std::error_code(error, std::generic_category()).message());
        }
        position += static_cast<std::size_t>(written);
    }
    if (fsync(descriptor) != 0) {
        const int error = errno;
        cleanup();
        return fail(AiGenError::io_error,
                    "failed syncing temporary output: " +
                        std::error_code(error, std::generic_category()).message());
    }
    if (close(descriptor) != 0) {
        descriptor = -1;
        cleanup();
        return fail(AiGenError::io_error, "failed closing temporary output");
    }
    descriptor = -1;
    if (rename(temporary.c_str(), path.c_str()) != 0) {
        const int error = errno;
        cleanup();
        return fail(AiGenError::io_error,
                    "failed replacing " + path.string() + ": " +
                        std::error_code(error, std::generic_category()).message());
    }
    return {};
}

#endif

}  // namespace ws::ai_gen::detail
