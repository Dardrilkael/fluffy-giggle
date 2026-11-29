#include "data_io.hpp"

#include <charconv>
#include <cmath>
#include <fstream>
#include <limits>
#include <string>
#include <string_view>
#include <system_error>

namespace {

using namespace ws::ai_gen;

ws::core::unexpected<ws::core::Error> data_error(std::string message) {
    return ws::core::fail(1, "ai_gen_trainer", std::move(message));
}

bool parse_float(std::string_view text, float& value) {
    const auto result = std::from_chars(text.data(), text.data() + text.size(), value,
                                        std::chars_format::general);
    return !text.empty() && result.ec == std::errc{} &&
           result.ptr == text.data() + text.size() && std::isfinite(value);
}

bool parse_id(std::string_view text, std::uint32_t& value) {
    const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
    return !text.empty() && result.ec == std::errc{} &&
           result.ptr == text.data() + text.size();
}

ws::core::Result<std::size_t> volume(ImageShape shape) {
    std::size_t result = 0;
    if (shape.channels == 0 || shape.height == 0 || shape.width == 0 ||
        shape.channels > std::numeric_limits<std::size_t>::max() / shape.height) {
        return data_error("invalid image tensor shape");
    }
    result = shape.channels * shape.height;
    if (result > std::numeric_limits<std::size_t>::max() / shape.width) {
        return data_error("image tensor shape overflows");
    }
    return result * shape.width;
}

std::string location(const std::filesystem::path& path, std::size_t line,
                     std::size_t column) {
    return path.string() + ":" + std::to_string(line) + ":" +
           std::to_string(column + 1) + ": ";
}

}  // namespace

ws::core::Result<MultimodalDataset> read_multimodal_csv(
    const std::filesystem::path& path, const MultimodalSpec& spec, bool targets) {
    try {
        std::size_t image_width = 0;
        if (spec.image) {
            WS_TRY_ASSIGN(image_width, volume(spec.image->input));
        }
        const std::size_t token_width = spec.text ? spec.text->sequence_length : 0;
        std::size_t target_width = 0;
        bool class_target = false;
        if (targets) {
            if (const auto* classes = std::get_if<ClassOutput>(&spec.output)) {
                target_width = 1;
                class_target = true;
                (void)classes;
            } else {
                WS_TRY_ASSIGN(target_width,
                              volume(std::get<ImageOutput>(spec.output).shape));
            }
        }
        if (image_width > std::numeric_limits<std::size_t>::max() - token_width ||
            image_width + token_width >
                std::numeric_limits<std::size_t>::max() - target_width) {
            return data_error("CSV column count overflows");
        }
        const std::size_t columns = image_width + token_width + target_width;
        std::ifstream input(path, std::ios::binary);
        if (!input) return data_error("cannot open CSV file: " + path.string());

        MultimodalDataset data;
        std::string line;
        std::size_t line_number = 0;
        while (std::getline(input, line)) {
            ++line_number;
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.empty()) {
                return data_error(path.string() + ":" + std::to_string(line_number) +
                                  ": blank lines are not allowed");
            }
            if (line.find('"') != std::string::npos) {
                return data_error(path.string() + ":" + std::to_string(line_number) +
                                  ": quoted CSV is not supported");
            }
            std::size_t column = 0;
            std::size_t first = 0;
            while (true) {
                const std::size_t comma = line.find(',', first);
                const std::string_view field(line.data() + first,
                                             (comma == std::string::npos ? line.size()
                                                                        : comma) - first);
                if (column == columns) {
                    return data_error(path.string() + ":" +
                                      std::to_string(line_number) +
                                      ": too many columns (expected " +
                                      std::to_string(columns) + ")");
                }
                if (column < image_width ||
                    (!class_target && column >= image_width + token_width)) {
                    float value = 0.0F;
                    if (!parse_float(field, value)) {
                        return data_error(location(path, line_number, column) +
                                          "invalid finite number");
                    }
                    if (column < image_width) {
                        data.inputs.images.push_back(value);
                    } else {
                        data.image_targets.push_back(value);
                    }
                } else {
                    std::uint32_t value = 0;
                    if (!parse_id(field, value)) {
                        return data_error(location(path, line_number, column) +
                                          "expected an unsigned 32-bit integer ID");
                    }
                    if (column < image_width + token_width) {
                        if (value >= spec.text->vocabulary_size) {
                            return data_error(location(path, line_number, column) +
                                              "token ID exceeds the model vocabulary");
                        }
                        data.inputs.tokens.push_back(value);
                    } else {
                        if (value >= std::get<ClassOutput>(spec.output).classes) {
                            return data_error(location(path, line_number, column) +
                                              "class ID exceeds the model class count");
                        }
                        data.class_targets.push_back(value);
                    }
                }
                ++column;
                if (comma == std::string::npos) break;
                first = comma + 1;
            }
            if (column != columns) {
                return data_error(path.string() + ":" + std::to_string(line_number) +
                                  ": expected " + std::to_string(columns) +
                                  " columns, got " + std::to_string(column));
            }
            ++data.inputs.rows;
        }
        if (input.bad()) return data_error("failed while reading CSV file: " + path.string());
        if (data.inputs.rows == 0) {
            return data_error("CSV file contains no samples: " + path.string());
        }
        return data;
    } catch (const std::exception& error) {
        return data_error("could not read CSV: " + std::string(error.what()));
    } catch (...) {
        return data_error("could not read CSV: unknown exception");
    }
}
