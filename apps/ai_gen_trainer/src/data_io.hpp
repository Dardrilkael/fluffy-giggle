#pragma once

#include <ws/ai_gen/ai_gen.hpp>

#include <filesystem>

// With targets=false only input columns are read; the target vectors stay empty.
[[nodiscard]] ws::core::Result<ws::ai_gen::MultimodalDataset> read_multimodal_csv(
    const std::filesystem::path& path, const ws::ai_gen::MultimodalSpec& spec,
    bool targets);
