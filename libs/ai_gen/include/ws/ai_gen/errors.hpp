#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

#include <ws/core/result.hpp>

namespace ws::ai_gen {

// Public failures use category "ai_gen". Codes are append-only: never
// renumber an existing value when the library grows.
enum class AiGenError : std::int32_t {
    invalid_argument = 1,
    io_error = 2,
    invalid_model = 3,
    unsupported_version = 4,
    numerical_failure = 5,
    out_of_memory = 6,
    exception = 7,
    dataset_mismatch = 8,
    invalid_checkpoint = 9,
    training_running = 10,
};

[[nodiscard]] constexpr std::string_view describe(AiGenError code) noexcept {
    switch (code) {
        case AiGenError::invalid_argument: return "invalid argument";
        case AiGenError::io_error: return "I/O error";
        case AiGenError::invalid_model: return "invalid model";
        case AiGenError::unsupported_version: return "unsupported model version";
        case AiGenError::numerical_failure: return "numerical failure";
        case AiGenError::out_of_memory: return "out of memory";
        case AiGenError::exception: return "internal exception";
        case AiGenError::dataset_mismatch: return "training dataset mismatch";
        case AiGenError::invalid_checkpoint: return "invalid checkpoint";
        case AiGenError::training_running: return "training session is running";
    }
    return "unknown ai_gen error";
}

[[nodiscard]] inline ws::core::Error make_ai_gen_error(
    AiGenError code, std::string message) {
    return ws::core::make_error(static_cast<std::int32_t>(code), "ai_gen",
                                std::move(message));
}

[[nodiscard]] inline ws::core::unexpected<ws::core::Error> fail(
    AiGenError code, std::string message = {}) {
    if (message.empty()) {
        message = std::string{describe(code)};
    }
    return ws::core::unexpected<ws::core::Error>(
        make_ai_gen_error(code, std::move(message)));
}

}  // namespace ws::ai_gen
