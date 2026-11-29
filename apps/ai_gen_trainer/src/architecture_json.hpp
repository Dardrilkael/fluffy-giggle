#pragma once

#include <ws/ai_gen/ai_gen.hpp>

#include <filesystem>

[[nodiscard]] ws::core::Result<ws::ai_gen::Architecture> load_architecture(
    const std::filesystem::path& path);
