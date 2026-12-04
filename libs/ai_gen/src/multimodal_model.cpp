#include "model_impl.hpp"

#include <algorithm>
#include <cmath>
#include <random>
#include <string>

namespace ws::ai_gen {

ws::core::Result<std::unique_ptr<Model::Impl>> Model::Impl::create(
    const MultimodalSpec& multimodal_spec, std::uint64_t seed) {
    std::size_t count = 0;
    std::size_t image_encoding = 0;
    std::size_t outputs = 0;
    WS_TRY(detail::validate_spec(multimodal_spec, count, image_encoding, outputs));
    auto impl = std::make_unique<Impl>();
    impl->spec = multimodal_spec;
    impl->parameter_count = count;
    impl->image_encoding_size = image_encoding;
    impl->output_size = outputs;
    std::mt19937_64 rng(seed);

    if (multimodal_spec.image) {
        ImageShape shape = multimodal_spec.image->input;
        impl->conv_layers.reserve(multimodal_spec.image->layers.size());
        for (const ImageLayerSpec& operation : multimodal_spec.image->layers) {
            if (const auto* conv = std::get_if<Conv2DSpec>(&operation)) {
                const std::size_t fan_in = shape.channels * conv->kernel_height *
                                           conv->kernel_width;
                const std::size_t fan_out = conv->output_channels *
                                            conv->kernel_height * conv->kernel_width;
                ConvLayer layer;
                layer.activation = conv->activation;
                layer.weights = Matrix(fan_in, conv->output_channels);
                layer.biases.assign(conv->output_channels, 0.0F);
                const float limit =
                    std::sqrt(6.0F / static_cast<float>(fan_in + fan_out));
                std::uniform_real_distribution<float> distribution(-limit, limit);
                for (std::size_t r = 0; r < layer.weights.rows(); ++r) {
                    for (std::size_t c = 0; c < layer.weights.cols(); ++c) {
                        // Logical kernels are [out][in][kernel_y][kernel_x].
                        // Matrix storage transposes that to input-major rows
                        // for im2col multiplication.
                        layer.weights(r, c) = distribution(rng);
                    }
                }
                impl->conv_layers.push_back(std::move(layer));
                const std::size_t padded_h = shape.height + 2 * conv->padding_height;
                const std::size_t padded_w = shape.width + 2 * conv->padding_width;
                shape = {conv->output_channels,
                         (padded_h - conv->kernel_height) / conv->stride_height + 1,
                         (padded_w - conv->kernel_width) / conv->stride_width + 1};
            } else {
                const auto& pool = std::get<Pool2DSpec>(operation);
                const std::size_t stride_h = pool.stride_height == 0
                                                 ? pool.kernel_height
                                                 : pool.stride_height;
                const std::size_t stride_w = pool.stride_width == 0
                                                 ? pool.kernel_width
                                                 : pool.stride_width;
                shape.height = (shape.height - pool.kernel_height) / stride_h + 1;
                shape.width = (shape.width - pool.kernel_width) / stride_w + 1;
            }
        }
    }

    std::size_t trunk_input = image_encoding;
    if (multimodal_spec.text) {
        const auto& text = *multimodal_spec.text;
        impl->embeddings = Matrix(text.vocabulary_size, text.embedding_size);
        const float limit = 1.0F / std::sqrt(static_cast<float>(text.embedding_size));
        std::uniform_real_distribution<float> distribution(-limit, limit);
        for (std::size_t r = 0; r < impl->embeddings.rows(); ++r) {
            for (std::size_t c = 0; c < impl->embeddings.cols(); ++c) {
                impl->embeddings(r, c) = distribution(rng);
            }
        }
        trunk_input += text.embedding_size;
    }

    impl->layers.reserve(multimodal_spec.trunk.size());
    for (const LayerSpec& layer_spec : multimodal_spec.trunk) {
        Layer layer;
        layer.activation = layer_spec.activation;
        layer.weights = Matrix(trunk_input, layer_spec.units);
        layer.biases.assign(layer_spec.units, 0.0F);
        const float limit =
            std::sqrt(6.0F / static_cast<float>(trunk_input + layer_spec.units));
        std::uniform_real_distribution<float> distribution(-limit, limit);
        for (std::size_t r = 0; r < layer.weights.rows(); ++r) {
            for (std::size_t c = 0; c < layer.weights.cols(); ++c) {
                layer.weights(r, c) = distribution(rng);
            }
        }
        impl->layers.push_back(std::move(layer));
        trunk_input = layer_spec.units;
    }
    return impl;
}

ws::core::Result<Model::Impl::Matrix> Model::Impl::forward_multimodal(
    const MultimodalInputs& inputs, MultimodalForwardPass* cache) const {
    const auto* multimodal = std::get_if<MultimodalSpec>(&spec);
    if (multimodal == nullptr) {
        return fail(AiGenError::invalid_argument,
                    "multimodal forward called for a dense model");
    }
    if (inputs.rows == 0) {
        return fail(AiGenError::invalid_argument, "forward batch cannot be empty");
    }
    WS_TRY(detail::validate_inputs(inputs, *multimodal));
    MultimodalForwardPass local_cache;
    MultimodalForwardPass& forward_cache = cache != nullptr ? *cache : local_cache;
    forward_cache = MultimodalForwardPass{};

    Matrix encoding;
    if (multimodal->image) {
        WS_TRY_ASSIGN(encoding, detail::forward_image(*multimodal, conv_layers,
                                                      inputs, forward_cache));
    }
    if (multimodal->text) {
        const auto& text = *multimodal->text;
        if (embeddings.rows() != text.vocabulary_size ||
            embeddings.cols() != text.embedding_size) {
            return fail(AiGenError::invalid_model, "embedding tensor shape mismatch");
        }
        Matrix pooled(inputs.rows, text.embedding_size);
        const float scale = 1.0F / static_cast<float>(text.sequence_length);
        for (std::size_t b = 0; b < inputs.rows; ++b) {
            for (std::size_t position = 0; position < text.sequence_length; ++position) {
                const std::uint32_t token =
                    inputs.tokens[b * text.sequence_length + position];
                for (std::size_t e = 0; e < text.embedding_size; ++e) {
                    pooled(b, e) += embeddings(token, e) * scale;
                }
            }
            for (std::size_t e = 0; e < text.embedding_size; ++e) {
                if (!std::isfinite(pooled(b, e))) {
                    return fail(AiGenError::numerical_failure,
                                "non-finite pooled text encoding");
                }
            }
        }
        forward_cache.text_pooled = pooled;
        if (encoding.rows() == 0) {
            encoding = std::move(pooled);
        } else {
            Matrix joined(inputs.rows, encoding.cols() + text.embedding_size);
            for (std::size_t b = 0; b < inputs.rows; ++b) {
                for (std::size_t c = 0; c < encoding.cols(); ++c) {
                    joined(b, c) = encoding(b, c);
                }
                for (std::size_t e = 0; e < text.embedding_size; ++e) {
                    joined(b, encoding.cols() + e) = pooled(b, e);
                }
            }
            encoding = std::move(joined);
        }
    }
    if (encoding.rows() == 0) {
        return fail(AiGenError::invalid_model, "multimodal encoding is empty");
    }
    WS_TRY_ASSIGN(auto output,
                  detail::forward_dense_layers(layers, std::move(encoding),
                                               &forward_cache.trunk));
    if (std::holds_alternative<ClassOutput>(multimodal->output)) {
        for (std::size_t r = 0; r < output.rows(); ++r) {
            float maximum = output(r, 0);
            for (std::size_t c = 1; c < output.cols(); ++c) {
                maximum = std::max(maximum, output(r, c));
            }
            double sum = 0.0;
            for (std::size_t c = 0; c < output.cols(); ++c) {
                sum += std::exp(static_cast<double>(output(r, c)) - maximum);
            }
            if (!(sum > 0.0) || !std::isfinite(sum)) {
                return fail(AiGenError::numerical_failure, "softmax normalization failed");
            }
            for (std::size_t c = 0; c < output.cols(); ++c) {
                output(r, c) = static_cast<float>(
                    std::exp(static_cast<double>(output(r, c)) - maximum) / sum);
            }
        }
        if (cache != nullptr) {
            forward_cache.trunk.activations.back() = output;
        }
    }
    return output;
}

ws::core::Result<std::vector<float>> Model::Impl::predict_batch(
    const MultimodalInputs& inputs) const {
    if (inputs.rows == 0) {
        if (!inputs.images.empty() || !inputs.tokens.empty()) {
            return fail(AiGenError::invalid_argument,
                        "an empty batch cannot contain input storage");
        }
        return std::vector<float>{};
    }
    WS_TRY_ASSIGN(auto output, forward_multimodal(inputs, nullptr));
    return std::vector<float>(output.data(),
                              output.data() + output.rows() * output.cols());
}

ws::core::Result<std::vector<std::uint32_t>> Model::Impl::predict_classes(
    const MultimodalInputs& inputs) const {
    const auto* multimodal = std::get_if<MultimodalSpec>(&spec);
    if (multimodal == nullptr ||
        !std::holds_alternative<ClassOutput>(multimodal->output)) {
        return fail(AiGenError::invalid_argument,
                    "predict_classes requires a class-output model");
    }
    if (inputs.rows == 0) {
        if (!inputs.images.empty() || !inputs.tokens.empty()) {
            return fail(AiGenError::invalid_argument,
                        "an empty batch cannot contain input storage");
        }
        return std::vector<std::uint32_t>{};
    }
    WS_TRY_ASSIGN(auto output, forward_multimodal(inputs, nullptr));
    std::vector<std::uint32_t> classes(inputs.rows, 0);
    for (std::size_t r = 0; r < output.rows(); ++r) {
        for (std::size_t c = 1; c < output.cols(); ++c) {
            if (output(r, c) > output(r, classes[r])) {
                classes[r] = static_cast<std::uint32_t>(c);
            }
        }
    }
    return classes;
}

ws::core::Result<Model> Model::create(const MultimodalSpec& spec,
                                      std::uint64_t seed) {
    try {
        WS_TRY_ASSIGN(auto impl, Impl::create(spec, seed));
        return Model(std::move(impl));
    } catch (...) {
        return detail::current_exception("create multimodal model");
    }
}

}  // namespace ws::ai_gen
