#include "model_impl.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>

namespace ws::ai_gen::detail {
namespace {

[[nodiscard]] bool valid_u32(std::size_t value) noexcept {
    return value > 0 && value <= std::numeric_limits<std::uint32_t>::max();
}

[[nodiscard]] ws::core::Status validate_shape(const ImageShape& shape,
                                              std::string_view name) {
    std::size_t volume = 0;
    if (!valid_u32(shape.channels) || !valid_u32(shape.height) ||
        !valid_u32(shape.width) || !image_volume(shape, volume) || volume == 0) {
        return fail(AiGenError::invalid_argument,
                    std::string{name} + " has an invalid or overflowing shape");
    }
    return {};
}

[[nodiscard]] ws::core::Status validate_dense_layers(
    const std::vector<LayerSpec>& layers, std::size_t input_size,
    std::size_t& parameter_count) {
    if (layers.empty() || layers.size() > std::numeric_limits<std::uint32_t>::max()) {
        return fail(AiGenError::invalid_argument,
                    "network must have 1..uint32_max non-input layers");
    }
    std::size_t previous = input_size;
    for (std::size_t i = 0; i < layers.size(); ++i) {
        const LayerSpec& layer = layers[i];
        if (!valid_u32(layer.units)) {
            return fail(AiGenError::invalid_argument,
                        "layer " + std::to_string(i) +
                            " units must be in 1..uint32_max");
        }
        if (activation_name(layer.activation) == "unknown") {
            return fail(AiGenError::invalid_argument,
                        "layer " + std::to_string(i) + " has an unknown activation");
        }
        std::size_t weights = 0;
        std::size_t with_biases = 0;
        if (!checked_multiply(previous, layer.units, weights) ||
            !checked_add(weights, layer.units, with_biases) ||
            !checked_add(parameter_count, with_biases, parameter_count)) {
            return fail(AiGenError::invalid_argument,
                        "network parameter count overflows size_t");
        }
        previous = layer.units;
    }
    return {};
}

}  // namespace

ws::core::Status validate_spec(const NetworkSpec& spec,
                               std::size_t& parameter_count) {
    parameter_count = 0;
    if (!valid_u32(spec.input_size)) {
        return fail(AiGenError::invalid_argument,
                    "network input size must be in 1..uint32_max");
    }
    return validate_dense_layers(spec.layers, spec.input_size, parameter_count);
}

ws::core::Status validate_spec(const MultimodalSpec& spec,
                               std::size_t& parameter_count,
                               std::size_t& image_encoding_size,
                               std::size_t& output_size) {
    parameter_count = 0;
    image_encoding_size = 0;
    output_size = 0;
    if (!spec.image && !spec.text) {
        return fail(AiGenError::invalid_argument,
                    "a multimodal model needs an image or text encoder");
    }
    if (spec.image) {
        WS_TRY(validate_shape(spec.image->input, "image input"));
        ImageShape shape = spec.image->input;
        for (std::size_t i = 0; i < spec.image->layers.size(); ++i) {
            const ImageLayerSpec& operation = spec.image->layers[i];
            if (const auto* conv = std::get_if<Conv2DSpec>(&operation)) {
                if (!valid_u32(conv->output_channels) ||
                    !valid_u32(conv->kernel_height) ||
                    !valid_u32(conv->kernel_width) ||
                    !valid_u32(conv->stride_height) ||
                    !valid_u32(conv->stride_width) ||
                    conv->padding_height > std::numeric_limits<std::uint32_t>::max() ||
                    conv->padding_width > std::numeric_limits<std::uint32_t>::max() ||
                    activation_name(conv->activation) == "unknown") {
                    return fail(AiGenError::invalid_argument,
                                "invalid convolution descriptor at image layer " +
                                    std::to_string(i));
                }
                std::size_t padded_h = 0;
                std::size_t padded_w = 0;
                std::size_t padding_h = 0;
                std::size_t padding_w = 0;
                if (!checked_multiply(conv->padding_height, 2, padding_h) ||
                    !checked_multiply(conv->padding_width, 2, padding_w) ||
                    !checked_add(shape.height, padding_h, padded_h) ||
                    !checked_add(shape.width, padding_w, padded_w) ||
                    padded_h < conv->kernel_height ||
                    padded_w < conv->kernel_width) {
                    return fail(AiGenError::invalid_argument,
                                "convolution window exceeds the padded image");
                }
                std::size_t kernel = 0;
                std::size_t weights = 0;
                std::size_t with_biases = 0;
                if (!checked_multiply(conv->kernel_height, conv->kernel_width, kernel) ||
                    !checked_multiply(kernel, shape.channels, kernel) ||
                    !checked_multiply(kernel, conv->output_channels, weights) ||
                    !checked_add(weights, conv->output_channels, with_biases) ||
                    !checked_add(parameter_count, with_biases, parameter_count)) {
                    return fail(AiGenError::invalid_argument,
                                "convolution parameter count overflows size_t");
                }
                shape = ImageShape{
                    conv->output_channels,
                    (padded_h - conv->kernel_height) / conv->stride_height + 1,
                    (padded_w - conv->kernel_width) / conv->stride_width + 1};
            } else if (const auto* pool = std::get_if<Pool2DSpec>(&operation)) {
                if (!valid_u32(pool->kernel_height) ||
                    !valid_u32(pool->kernel_width) ||
                    (pool->kind != PoolKind::max &&
                     pool->kind != PoolKind::average)) {
                    return fail(AiGenError::invalid_argument,
                                "invalid pooling descriptor at image layer " +
                                    std::to_string(i));
                }
                const std::size_t stride_h = pool->stride_height == 0
                                                 ? pool->kernel_height
                                                 : pool->stride_height;
                const std::size_t stride_w = pool->stride_width == 0
                                                 ? pool->kernel_width
                                                 : pool->stride_width;
                if (!valid_u32(stride_h) || !valid_u32(stride_w) ||
                    shape.height < pool->kernel_height ||
                    shape.width < pool->kernel_width) {
                    return fail(AiGenError::invalid_argument,
                                "pooling window exceeds the image");
                }
                shape.height = (shape.height - pool->kernel_height) / stride_h + 1;
                shape.width = (shape.width - pool->kernel_width) / stride_w + 1;
            } else {
                return fail(AiGenError::invalid_argument, "unknown image operation");
            }
            std::size_t volume = 0;
            if (!image_volume(shape, volume) || volume == 0) {
                return fail(AiGenError::invalid_argument, "image shape overflow");
            }
        }
        WS_TRY(validate_shape(shape, "image encoding"));
        if (!image_volume(shape, image_encoding_size)) {
            return fail(AiGenError::invalid_argument, "image encoding volume overflow");
        }
    }
    std::size_t trunk_input = image_encoding_size;
    if (spec.text) {
        if (!valid_u32(spec.text->vocabulary_size) ||
            !valid_u32(spec.text->sequence_length) ||
            !valid_u32(spec.text->embedding_size)) {
            return fail(AiGenError::invalid_argument,
                        "text vocabulary, sequence and embedding sizes must be nonzero");
        }
        std::size_t embedding_values = 0;
        if (!checked_multiply(spec.text->vocabulary_size,
                              spec.text->embedding_size, embedding_values) ||
            !checked_add(parameter_count, embedding_values, parameter_count) ||
            !checked_add(trunk_input, spec.text->embedding_size, trunk_input)) {
            return fail(AiGenError::invalid_argument,
                        "text embedding size overflows size_t");
        }
    }
    WS_TRY(validate_dense_layers(spec.trunk, trunk_input, parameter_count));
    if (const auto* classes = std::get_if<ClassOutput>(&spec.output)) {
        if (!valid_u32(classes->classes) ||
            spec.trunk.back().units != classes->classes ||
            spec.trunk.back().activation != Activation::linear) {
            return fail(AiGenError::invalid_argument,
                        "class output needs matching linear trunk logits");
        }
        output_size = classes->classes;
    } else if (const auto* image = std::get_if<ImageOutput>(&spec.output)) {
        WS_TRY(validate_shape(image->shape, "image output"));
        if (!image_volume(image->shape, output_size)) {
            return fail(AiGenError::invalid_argument, "image output volume overflow");
        }
        if (spec.trunk.back().units != output_size) {
            return fail(AiGenError::invalid_argument,
                        "image output volume must match the trunk output width");
        }
    } else {
        return fail(AiGenError::invalid_argument, "unknown multimodal output");
    }
    return {};
}

ws::core::Status validate_options(const TrainingOptions& options) {
    if (options.epochs == 0 || options.batch_size == 0) {
        return fail(AiGenError::invalid_argument,
                    "epochs and batch size must be nonzero");
    }
    if (!std::isfinite(options.learning_rate) || options.learning_rate <= 0.0F ||
        !std::isfinite(options.adam_epsilon) || options.adam_epsilon <= 0.0F ||
        !std::isfinite(options.adam_beta1) || options.adam_beta1 < 0.0F ||
        options.adam_beta1 >= 1.0F || !std::isfinite(options.adam_beta2) ||
        options.adam_beta2 < 0.0F || options.adam_beta2 >= 1.0F) {
        return fail(AiGenError::invalid_argument,
                    "invalid learning rate or Adam constants");
    }
    if (options.optimizer != Optimizer::sgd && options.optimizer != Optimizer::adam) {
        return fail(AiGenError::invalid_argument, "unknown optimizer");
    }
    return {};
}

ws::core::Status validate_data(const Dataset& dataset, const NetworkSpec& spec) {
    if (dataset.rows == 0) {
        return fail(AiGenError::invalid_argument,
                    "training dataset must contain at least one row");
    }
    if (dataset.input_size != spec.input_size ||
        dataset.output_size != spec.layers.back().units) {
        return fail(AiGenError::invalid_argument,
                    "dataset dimensions do not match the network");
    }
    std::size_t input_count = 0;
    std::size_t target_count = 0;
    if (!checked_multiply(dataset.rows, dataset.input_size, input_count) ||
        !checked_multiply(dataset.rows, dataset.output_size, target_count) ||
        dataset.inputs.size() != input_count || dataset.targets.size() != target_count) {
        return fail(AiGenError::invalid_argument,
                    "dataset storage does not match its dimensions");
    }
    const auto finite = [](float value) { return std::isfinite(value); };
    if (!std::all_of(dataset.inputs.begin(), dataset.inputs.end(), finite) ||
        !std::all_of(dataset.targets.begin(), dataset.targets.end(), finite)) {
        return fail(AiGenError::invalid_argument,
                    "training inputs and targets must all be finite");
    }
    return {};
}

ws::core::Status validate_inputs(const MultimodalInputs& inputs,
                                 const MultimodalSpec& spec) {
    if (inputs.rows == 0) {
        if (!inputs.images.empty() || !inputs.tokens.empty()) {
            return fail(AiGenError::invalid_argument,
                        "an empty batch cannot contain input storage");
        }
        return {};
    }
    if (spec.image) {
        std::size_t volume = 0;
        std::size_t expected = 0;
        if (!image_volume(spec.image->input, volume) ||
            !checked_multiply(inputs.rows, volume, expected) ||
            inputs.images.size() != expected) {
            return fail(AiGenError::invalid_argument,
                        "image storage does not match rows * input shape");
        }
        if (!std::all_of(inputs.images.begin(), inputs.images.end(),
                         [](float value) { return std::isfinite(value); })) {
            return fail(AiGenError::invalid_argument, "image inputs must be finite");
        }
    } else if (!inputs.images.empty()) {
        return fail(AiGenError::invalid_argument,
                    "image values were supplied to a model without image input");
    }
    if (spec.text) {
        std::size_t expected = 0;
        if (!checked_multiply(inputs.rows, spec.text->sequence_length, expected) ||
            inputs.tokens.size() != expected) {
            return fail(AiGenError::invalid_argument,
                        "token storage does not match rows * sequence length");
        }
        for (const std::uint32_t token : inputs.tokens) {
            if (token >= spec.text->vocabulary_size) {
                return fail(AiGenError::invalid_argument, "token ID is outside the vocabulary");
            }
        }
    } else if (!inputs.tokens.empty()) {
        return fail(AiGenError::invalid_argument,
                    "tokens were supplied to a model without text input");
    }
    return {};
}

ws::core::Status validate_data(const MultimodalDataset& dataset,
                               const MultimodalSpec& spec,
                               std::size_t output_size) {
    if (dataset.inputs.rows == 0) {
        return fail(AiGenError::invalid_argument,
                    "training dataset must contain at least one row");
    }
    WS_TRY(validate_inputs(dataset.inputs, spec));
    if (const auto* classes = std::get_if<ClassOutput>(&spec.output)) {
        if (dataset.class_targets.size() != dataset.inputs.rows ||
            !dataset.image_targets.empty()) {
            return fail(AiGenError::invalid_argument,
                        "class targets do not match the dataset rows");
        }
        for (const std::uint32_t target : dataset.class_targets) {
            if (target >= classes->classes) {
                return fail(AiGenError::invalid_argument,
                            "class target is outside the output range");
            }
        }
    } else {
        std::size_t expected = 0;
        if (!checked_multiply(dataset.inputs.rows, output_size, expected) ||
            dataset.image_targets.size() != expected ||
            !dataset.class_targets.empty()) {
            return fail(AiGenError::invalid_argument,
                        "image targets do not match rows * output shape");
        }
        if (!std::all_of(dataset.image_targets.begin(), dataset.image_targets.end(),
                         [](float value) { return std::isfinite(value); })) {
            return fail(AiGenError::invalid_argument, "image targets must be finite");
        }
    }
    return {};
}

}  // namespace ws::ai_gen::detail
