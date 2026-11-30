#include "architecture_json.hpp"

#include <ws/settings/json.hpp>

#include <algorithm>
#include <array>
#include <fstream>
#include <iterator>
#include <limits>
#include <optional>
#include <set>
#include <string>
#include <string_view>

namespace {

using namespace ws::ai_gen;
using ws::settings::json::Array;
using ws::settings::json::Kind;
using ws::settings::json::Object;
using ws::settings::json::Value;

ws::core::unexpected<ws::core::Error> json_error(std::string message) {
    return ws::core::fail(1, "ai_gen_trainer", std::move(message));
}

// settings::json deliberately keeps only the last value for a duplicate key.
// Scan the source tokens first so architecture files can enforce the stricter
// duplicate-is-an-error contract. Malformed syntax is left to the full parser.
class DuplicateKeyScanner {
public:
    explicit DuplicateKeyScanner(std::string_view text) : text_(text) {}

    std::optional<std::string> scan() {
        if (text_.starts_with("\xEF\xBB\xBF")) position_ = 3;
        value(0);
        return duplicate_;
    }

private:
    void whitespace() {
        while (position_ < text_.size()) {
            const char c = text_[position_];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                ++position_;
            } else if (c == '/' && position_ + 1 < text_.size() &&
                       text_[position_ + 1] == '/') {
                position_ += 2;
                while (position_ < text_.size() && text_[position_] != '\n') ++position_;
            } else if (c == '/' && position_ + 1 < text_.size() &&
                       text_[position_ + 1] == '*') {
                position_ += 2;
                while (position_ + 1 < text_.size() &&
                       !(text_[position_] == '*' && text_[position_ + 1] == '/')) {
                    ++position_;
                }
                if (position_ + 1 < text_.size()) position_ += 2;
            } else {
                break;
            }
        }
    }

    std::optional<std::string> string_value() {
        if (position_ >= text_.size() || text_[position_] != '"') return std::nullopt;
        const std::size_t first = position_++;
        while (position_ < text_.size()) {
            if (text_[position_] == '\\') {
                position_ += std::min<std::size_t>(2, text_.size() - position_);
            } else if (text_[position_++] == '"') {
                auto parsed = ws::settings::json::parse(
                    text_.substr(first, position_ - first));
                if (parsed && parsed->is_text()) return *parsed->as_text();
                return std::nullopt;
            }
        }
        return std::nullopt;
    }

    void object(int depth) {
        ++position_;
        whitespace();
        std::set<std::string> keys;
        if (position_ < text_.size() && text_[position_] == '}') {
            ++position_;
            return;
        }
        while (position_ < text_.size() && !duplicate_) {
            auto key = string_value();
            if (!key) return;
            if (!keys.insert(*key).second) {
                duplicate_ = std::move(key);
                return;
            }
            whitespace();
            if (position_ >= text_.size() || text_[position_++] != ':') return;
            value(depth + 1);
            whitespace();
            if (position_ >= text_.size()) return;
            if (text_[position_] == '}') {
                ++position_;
                return;
            }
            if (text_[position_++] != ',') return;
            whitespace();
        }
    }

    void array(int depth) {
        ++position_;
        whitespace();
        if (position_ < text_.size() && text_[position_] == ']') {
            ++position_;
            return;
        }
        while (position_ < text_.size() && !duplicate_) {
            value(depth + 1);
            whitespace();
            if (position_ >= text_.size()) return;
            if (text_[position_] == ']') {
                ++position_;
                return;
            }
            if (text_[position_++] != ',') return;
            whitespace();
        }
    }

    void value(int depth) {
        whitespace();
        if (depth > 128 || position_ >= text_.size()) return;
        if (text_[position_] == '{') {
            object(depth);
        } else if (text_[position_] == '[') {
            array(depth);
        } else if (text_[position_] == '"') {
            (void)string_value();
        } else {
            while (position_ < text_.size()) {
                const char c = text_[position_];
                if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == ',' ||
                    c == ']' || c == '}' || c == '/') {
                    break;
                }
                ++position_;
            }
        }
    }

    std::string_view text_;
    std::size_t position_ = 0;
    std::optional<std::string> duplicate_;
};

ws::core::Status unique_keys(const Value& value, const std::string& path) {
    if (const auto* object = value.as_object()) {
        std::set<std::string_view> keys;
        for (const auto& [key, child] : *object) {
            if (!keys.insert(key).second) {
                return json_error(path + ": duplicate field '" + key + "'");
            }
            WS_TRY(unique_keys(child, path + "." + key));
        }
    } else if (const auto* array = value.as_array()) {
        for (std::size_t i = 0; i < array->size(); ++i) {
            WS_TRY(unique_keys((*array)[i], path + "[" + std::to_string(i) + "]"));
        }
    }
    return {};
}

ws::core::Result<const Object*> object_fields(
    const Value& value, const std::string& path,
    std::initializer_list<std::string_view> allowed,
    std::initializer_list<std::string_view> required) {
    const auto* object = value.as_object();
    if (object == nullptr) return json_error(path + ": expected an object");
    const std::set<std::string_view> names(allowed);
    for (const auto& [key, child] : *object) {
        if (!names.contains(key)) {
            return json_error(path + ": unknown field '" + key + "'");
        }
    }
    for (const std::string_view key : required) {
        if (object->find(key) == nullptr) {
            return json_error(path + ": missing field '" + std::string(key) + "'");
        }
    }
    return object;
}

const Value& field(const Object* object, std::string_view key) {
    return *object->find(key);
}

ws::core::Result<std::size_t> dimension(const Value& value, const std::string& path,
                                        bool allow_zero = false) {
    if (!value.is_integer()) return json_error(path + ": expected an integer");
    auto integer = value.get_integer();
    if (!integer) return json_error(path + ": invalid integer");
    const std::int64_t parsed = *integer;
    if (parsed < (allow_zero ? 0 : 1)) {
        return json_error(path + (allow_zero ? ": expected a nonnegative integer"
                                             : ": expected a positive integer"));
    }
    const auto converted = static_cast<std::uint64_t>(parsed);
    if (converted > std::numeric_limits<std::size_t>::max()) {
        return json_error(path + ": dimension is too large");
    }
    return static_cast<std::size_t>(converted);
}

ws::core::Result<std::array<std::size_t, 2>> dimensions_2(
    const Value& value, const std::string& path, bool allow_zero = false) {
    const auto* array = value.as_array();
    if (array == nullptr || array->size() != 2) {
        return json_error(path + ": expected [height,width]");
    }
    WS_TRY_ASSIGN(const auto height, dimension((*array)[0], path + "[0]", allow_zero));
    WS_TRY_ASSIGN(const auto width, dimension((*array)[1], path + "[1]", allow_zero));
    return std::array<std::size_t, 2>{height, width};
}

ws::core::Result<ImageShape> image_shape(const Value& value, const std::string& path) {
    const auto* array = value.as_array();
    if (array == nullptr || array->size() != 3) {
        return json_error(path + ": expected [channels,height,width]");
    }
    ImageShape shape;
    WS_TRY_ASSIGN(shape.channels, dimension((*array)[0], path + "[0]"));
    WS_TRY_ASSIGN(shape.height, dimension((*array)[1], path + "[1]"));
    WS_TRY_ASSIGN(shape.width, dimension((*array)[2], path + "[2]"));
    return shape;
}

ws::core::Result<Activation> activation(const Value& value, const std::string& path) {
    if (!value.is_text()) return json_error(path + ": expected an activation name");
    auto parsed = parse_activation(*value.as_text());
    if (!parsed) return json_error(path + ": " + parsed.error().message);
    return *parsed;
}

ws::core::Result<ImageEncoderSpec> parse_image(const Value& value) {
    WS_TRY_ASSIGN(const auto* root,
                  object_fields(value, "image", {"input", "layers"},
                                {"input", "layers"}));
    ImageEncoderSpec image;
    WS_TRY_ASSIGN(image.input, image_shape(field(root, "input"), "image.input"));
    const auto* layers = field(root, "layers").as_array();
    if (layers == nullptr) return json_error("image.layers: expected an array");
    image.layers.reserve(layers->size());
    for (std::size_t i = 0; i < layers->size(); ++i) {
        const std::string path = "image.layers[" + std::to_string(i) + "]";
        const Value& item = (*layers)[i];
        const auto* object = item.as_object();
        const Value* kind = object == nullptr ? nullptr : object->find("type");
        if (kind == nullptr || !kind->is_text()) {
            return json_error(path + ".type: expected conv2d, max_pool or average_pool");
        }
        const std::string& name = *kind->as_text();
        if (name == "conv2d") {
            WS_TRY_ASSIGN(object, object_fields(
                item, path,
                {"type", "output_channels", "kernel", "stride", "padding", "activation"},
                {"type", "output_channels", "kernel", "activation"}));
            Conv2DSpec conv;
            WS_TRY_ASSIGN(conv.output_channels,
                          dimension(field(object, "output_channels"),
                                    path + ".output_channels"));
            WS_TRY_ASSIGN(const auto kernel,
                          dimensions_2(field(object, "kernel"), path + ".kernel"));
            conv.kernel_height = kernel[0];
            conv.kernel_width = kernel[1];
            if (const Value* stride = object->find("stride")) {
                WS_TRY_ASSIGN(const auto pair, dimensions_2(*stride, path + ".stride"));
                conv.stride_height = pair[0];
                conv.stride_width = pair[1];
            }
            if (const Value* padding = object->find("padding")) {
                WS_TRY_ASSIGN(const auto pair,
                              dimensions_2(*padding, path + ".padding", true));
                conv.padding_height = pair[0];
                conv.padding_width = pair[1];
            }
            WS_TRY_ASSIGN(conv.activation,
                          activation(field(object, "activation"), path + ".activation"));
            image.layers.emplace_back(conv);
        } else if (name == "max_pool" || name == "average_pool") {
            WS_TRY_ASSIGN(object, object_fields(item, path,
                                                {"type", "kernel", "stride"},
                                                {"type", "kernel"}));
            Pool2DSpec pool;
            pool.kind = name == "max_pool" ? PoolKind::max : PoolKind::average;
            WS_TRY_ASSIGN(const auto kernel,
                          dimensions_2(field(object, "kernel"), path + ".kernel"));
            pool.kernel_height = kernel[0];
            pool.kernel_width = kernel[1];
            if (const Value* stride = object->find("stride")) {
                WS_TRY_ASSIGN(const auto pair,
                              dimensions_2(*stride, path + ".stride", true));
                pool.stride_height = pair[0];
                pool.stride_width = pair[1];
            }
            image.layers.emplace_back(pool);
        } else {
            return json_error(path + ".type: unknown image operation '" + name + "'");
        }
    }
    return image;
}

ws::core::Result<TextEncoderSpec> parse_text(const Value& value) {
    WS_TRY_ASSIGN(const auto* root, object_fields(
        value, "text", {"vocabulary_size", "sequence_length", "embedding_size"},
        {"vocabulary_size", "sequence_length", "embedding_size"}));
    TextEncoderSpec text;
    WS_TRY_ASSIGN(text.vocabulary_size,
                  dimension(field(root, "vocabulary_size"), "text.vocabulary_size"));
    WS_TRY_ASSIGN(text.sequence_length,
                  dimension(field(root, "sequence_length"), "text.sequence_length"));
    WS_TRY_ASSIGN(text.embedding_size,
                  dimension(field(root, "embedding_size"), "text.embedding_size"));
    return text;
}

ws::core::Result<std::vector<LayerSpec>> parse_trunk(const Value& value) {
    const auto* layers = value.as_array();
    if (layers == nullptr) return json_error("trunk: expected an array");
    std::vector<LayerSpec> trunk;
    trunk.reserve(layers->size());
    for (std::size_t i = 0; i < layers->size(); ++i) {
        const std::string path = "trunk[" + std::to_string(i) + "]";
        WS_TRY_ASSIGN(const auto* root, object_fields((*layers)[i], path,
                                                      {"units", "activation"},
                                                      {"units", "activation"}));
        LayerSpec layer;
        WS_TRY_ASSIGN(layer.units, dimension(field(root, "units"), path + ".units"));
        WS_TRY_ASSIGN(layer.activation,
                      activation(field(root, "activation"), path + ".activation"));
        trunk.push_back(layer);
    }
    return trunk;
}

ws::core::Result<MultimodalOutput> parse_output(const Value& value) {
    const auto* object = value.as_object();
    const Value* kind = object == nullptr ? nullptr : object->find("type");
    if (kind == nullptr || !kind->is_text()) {
        return json_error("output.type: expected class or image");
    }
    const std::string& name = *kind->as_text();
    if (name == "class") {
        WS_TRY_ASSIGN(object, object_fields(value, "output", {"type", "classes"},
                                            {"type", "classes"}));
        WS_TRY_ASSIGN(const auto classes,
                      dimension(field(object, "classes"), "output.classes"));
        return MultimodalOutput{ClassOutput{classes}};
    }
    if (name == "image") {
        WS_TRY_ASSIGN(object, object_fields(value, "output", {"type", "shape"},
                                            {"type", "shape"}));
        WS_TRY_ASSIGN(const auto shape,
                      image_shape(field(object, "shape"), "output.shape"));
        return MultimodalOutput{ImageOutput{shape}};
    }
    return json_error("output.type: unknown output kind '" + name + "'");
}

}  // namespace

ws::core::Result<Architecture> load_architecture(const std::filesystem::path& path) {
    try {
        std::ifstream input(path, std::ios::binary);
        if (!input) return json_error("cannot open architecture file: " + path.string());
        const std::string text((std::istreambuf_iterator<char>(input)),
                               std::istreambuf_iterator<char>());
        if (input.bad()) return json_error("failed reading architecture file: " + path.string());
        if (text.size() > 1024 * 1024) {
            return json_error("architecture file exceeds 1 MiB: " + path.string());
        }
        if (const auto duplicate = DuplicateKeyScanner(text).scan()) {
            return json_error(path.string() + ": duplicate field '" + *duplicate + "'");
        }
        auto parsed = ws::settings::json::parse(text);
        if (!parsed) {
            return json_error(path.string() + ": " + parsed.error().message);
        }
        WS_TRY(unique_keys(*parsed, path.string()));
        WS_TRY_ASSIGN(const auto* root, object_fields(
            *parsed, path.string(), {"image", "text", "trunk", "output"},
            {"trunk", "output"}));
        MultimodalSpec spec;
        if (const Value* image = root->find("image")) {
            WS_TRY_ASSIGN(spec.image, parse_image(*image));
        }
        if (const Value* text_encoder = root->find("text")) {
            WS_TRY_ASSIGN(spec.text, parse_text(*text_encoder));
        }
        if (!spec.image && !spec.text) {
            return json_error(path.string() + ": at least one of image or text is required");
        }
        WS_TRY_ASSIGN(spec.trunk, parse_trunk(field(root, "trunk")));
        WS_TRY_ASSIGN(spec.output, parse_output(field(root, "output")));
        return Architecture{std::move(spec)};
    } catch (const std::exception& error) {
        return json_error("could not load architecture: " + std::string(error.what()));
    } catch (...) {
        return json_error("could not load architecture: unknown exception");
    }
}
