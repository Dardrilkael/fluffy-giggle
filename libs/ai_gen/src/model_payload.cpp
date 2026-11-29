#include "binary.hpp"

#include <cmath>
#include <string>

namespace ws::ai_gen {
namespace {

using Matrix = ws::math::Matrix<float>;
using detail::BinaryReader;
using detail::BinaryWriter;

ws::core::Result<Activation> decode_activation(std::uint32_t id) {
    switch (id) {
        case 0: return Activation::linear;
        case 1: return Activation::relu;
        case 2: return Activation::sigmoid;
        case 3: return Activation::tanh;
        default:
            return fail(AiGenError::invalid_model,
                        "unknown activation id " + std::to_string(id));
    }
}

void write_dense_specs(BinaryWriter& writer, const std::vector<LayerSpec>& layers) {
    writer.write_u32(static_cast<std::uint32_t>(layers.size()));
    for (const LayerSpec& layer : layers) {
        writer.write_u32(static_cast<std::uint32_t>(layer.units));
        writer.write_u32(static_cast<std::uint32_t>(layer.activation));
    }
}

ws::core::Result<std::vector<LayerSpec>> read_dense_specs(BinaryReader& reader) {
    std::uint32_t count = 0;
    if (!reader.read_u32(count) || count == 0 ||
        count > reader.remaining() / 8) {
        return fail(AiGenError::invalid_model, "invalid dense layer count");
    }
    std::vector<LayerSpec> layers;
    layers.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i) {
        std::uint32_t units = 0;
        std::uint32_t activation = 0;
        if (!reader.read_u32(units) || !reader.read_u32(activation)) {
            return fail(AiGenError::invalid_model, "truncated dense layer descriptor");
        }
        WS_TRY_ASSIGN(auto decoded, decode_activation(activation));
        layers.push_back(LayerSpec{units, decoded});
    }
    return layers;
}

void write_dense_parameters(BinaryWriter& writer,
                            const std::vector<Model::Impl::Layer>& layers) {
    for (const auto& layer : layers) {
        writer.write_u64(layer.weights.rows() * layer.weights.cols());
        writer.write_u64(layer.biases.size());
        for (std::size_t r = 0; r < layer.weights.rows(); ++r) {
            for (std::size_t c = 0; c < layer.weights.cols(); ++c) {
                writer.write_float(layer.weights(r, c));
            }
        }
        for (const float bias : layer.biases) writer.write_float(bias);
    }
}

ws::core::Status read_dense_parameters(BinaryReader& reader,
                                       std::vector<Model::Impl::Layer>& layers) {
    for (auto& layer : layers) {
        std::uint64_t weights = 0;
        std::uint64_t biases = 0;
        if (!reader.read_u64(weights) || !reader.read_u64(biases) ||
            weights != layer.weights.rows() * layer.weights.cols() ||
            biases != layer.biases.size()) {
            return fail(AiGenError::invalid_model,
                        "dense tensor counts do not match the architecture");
        }
        for (std::size_t r = 0; r < layer.weights.rows(); ++r) {
            for (std::size_t c = 0; c < layer.weights.cols(); ++c) {
                if (!reader.read_float(layer.weights(r, c)) ||
                    !std::isfinite(layer.weights(r, c))) {
                    return fail(AiGenError::invalid_model,
                                "truncated or non-finite dense weights");
                }
            }
        }
        for (float& bias : layer.biases) {
            if (!reader.read_float(bias) || !std::isfinite(bias)) {
                return fail(AiGenError::invalid_model,
                            "truncated or non-finite dense biases");
            }
        }
    }
    return {};
}

ws::core::Status validate_finite_parameters(const Model::Impl& model) {
    const auto check_matrix = [](const Matrix& matrix, std::string_view name)
        -> ws::core::Status {
        for (std::size_t r = 0; r < matrix.rows(); ++r) {
            for (std::size_t c = 0; c < matrix.cols(); ++c) {
                if (!std::isfinite(matrix(r, c))) {
                    return fail(AiGenError::numerical_failure,
                                "cannot save non-finite " + std::string{name});
                }
            }
        }
        return {};
    };
    for (const auto& layer : model.layers) {
        WS_TRY(check_matrix(layer.weights, "dense weights"));
        for (const float bias : layer.biases) {
            if (!std::isfinite(bias)) {
                return fail(AiGenError::numerical_failure,
                            "cannot save non-finite dense biases");
            }
        }
    }
    for (const auto& layer : model.conv_layers) {
        WS_TRY(check_matrix(layer.weights, "convolution weights"));
        for (const float bias : layer.biases) {
            if (!std::isfinite(bias)) {
                return fail(AiGenError::numerical_failure,
                            "cannot save non-finite convolution biases");
            }
        }
    }
    if (model.embeddings.rows() != 0) {
        WS_TRY(check_matrix(model.embeddings, "embeddings"));
    }
    return {};
}

void write_shape(BinaryWriter& writer, const ImageShape& shape) {
    writer.write_u32(static_cast<std::uint32_t>(shape.channels));
    writer.write_u32(static_cast<std::uint32_t>(shape.height));
    writer.write_u32(static_cast<std::uint32_t>(shape.width));
}

ws::core::Result<ImageShape> read_shape(BinaryReader& reader) {
    std::uint32_t channels = 0;
    std::uint32_t height = 0;
    std::uint32_t width = 0;
    if (!reader.read_u32(channels) || !reader.read_u32(height) ||
        !reader.read_u32(width)) {
        return fail(AiGenError::invalid_model, "truncated image shape");
    }
    return ImageShape{channels, height, width};
}

}  // namespace

namespace detail {

ws::core::Status write_model_payload(const Model::Impl& model,
                                     BinaryWriter& writer) {
    WS_TRY(validate_finite_parameters(model));
    if (const auto* dense = std::get_if<NetworkSpec>(&model.spec)) {
        std::size_t parameters = 0;
        WS_TRY(validate_spec(*dense, parameters));
        if (parameters != model.parameter_count ||
            model.layers.size() != dense->layers.size()) {
            return fail(AiGenError::invalid_model, "dense model storage mismatch");
        }
        writer.write_u32(0);  // NetworkSpec
        writer.write_u32(static_cast<std::uint32_t>(dense->input_size));
        write_dense_specs(writer, dense->layers);
        write_dense_parameters(writer, model.layers);
        return {};
    }

    const auto& spec = std::get<MultimodalSpec>(model.spec);
    std::size_t parameters = 0;
    std::size_t image_encoding = 0;
    std::size_t output_size = 0;
    WS_TRY(validate_spec(spec, parameters, image_encoding, output_size));
    if (parameters != model.parameter_count ||
        image_encoding != model.image_encoding_size || output_size != model.output_size) {
        return fail(AiGenError::invalid_model, "multimodal model storage mismatch");
    }
    writer.write_u32(1);  // MultimodalSpec
    writer.write_u32(spec.image ? 1U : 0U);
    writer.write_u32(spec.text ? 1U : 0U);
    if (spec.image) {
        write_shape(writer, spec.image->input);
        writer.write_u32(static_cast<std::uint32_t>(spec.image->layers.size()));
        for (const ImageLayerSpec& operation : spec.image->layers) {
            if (const auto* conv = std::get_if<Conv2DSpec>(&operation)) {
                writer.write_u32(0);
                writer.write_u32(static_cast<std::uint32_t>(conv->output_channels));
                writer.write_u32(static_cast<std::uint32_t>(conv->kernel_height));
                writer.write_u32(static_cast<std::uint32_t>(conv->kernel_width));
                writer.write_u32(static_cast<std::uint32_t>(conv->stride_height));
                writer.write_u32(static_cast<std::uint32_t>(conv->stride_width));
                writer.write_u32(static_cast<std::uint32_t>(conv->padding_height));
                writer.write_u32(static_cast<std::uint32_t>(conv->padding_width));
                writer.write_u32(static_cast<std::uint32_t>(conv->activation));
            } else {
                const auto& pool = std::get<Pool2DSpec>(operation);
                writer.write_u32(1);
                writer.write_u32(static_cast<std::uint32_t>(pool.kind));
                writer.write_u32(static_cast<std::uint32_t>(pool.kernel_height));
                writer.write_u32(static_cast<std::uint32_t>(pool.kernel_width));
                writer.write_u32(static_cast<std::uint32_t>(pool.stride_height));
                writer.write_u32(static_cast<std::uint32_t>(pool.stride_width));
            }
        }
        const std::size_t convolution_count = static_cast<std::size_t>(
            std::count_if(spec.image->layers.begin(), spec.image->layers.end(),
                          [](const ImageLayerSpec& operation) {
                              return std::holds_alternative<Conv2DSpec>(operation);
                          }));
        if (convolution_count != model.conv_layers.size()) {
            return fail(AiGenError::invalid_model, "convolution tensor count mismatch");
        }
    } else if (!model.conv_layers.empty()) {
        return fail(AiGenError::invalid_model, "convolutions without an image encoder");
    }
    if (spec.text) {
        writer.write_u32(static_cast<std::uint32_t>(spec.text->vocabulary_size));
        writer.write_u32(static_cast<std::uint32_t>(spec.text->sequence_length));
        writer.write_u32(static_cast<std::uint32_t>(spec.text->embedding_size));
        if (model.embeddings.rows() != spec.text->vocabulary_size ||
            model.embeddings.cols() != spec.text->embedding_size) {
            return fail(AiGenError::invalid_model, "embedding tensor shape mismatch");
        }
    } else if (model.embeddings.rows() != 0) {
        return fail(AiGenError::invalid_model, "embeddings without a text encoder");
    }
    write_dense_specs(writer, spec.trunk);
    if (const auto* classes = std::get_if<ClassOutput>(&spec.output)) {
        writer.write_u32(0);
        writer.write_u32(static_cast<std::uint32_t>(classes->classes));
    } else {
        writer.write_u32(1);
        write_shape(writer, std::get<ImageOutput>(spec.output).shape);
    }

    // All descriptors precede all tensors. Checkpoints embed this same payload.
    for (const auto& layer : model.conv_layers) {
        writer.write_u64(layer.weights.rows() * layer.weights.cols());
        writer.write_u64(layer.biases.size());
        for (std::size_t r = 0; r < layer.weights.rows(); ++r) {
            for (std::size_t c = 0; c < layer.weights.cols(); ++c) {
                writer.write_float(layer.weights(r, c));
            }
        }
        for (const float bias : layer.biases) writer.write_float(bias);
    }
    if (spec.text) {
        writer.write_u64(model.embeddings.rows() * model.embeddings.cols());
        for (std::size_t r = 0; r < model.embeddings.rows(); ++r) {
            for (std::size_t c = 0; c < model.embeddings.cols(); ++c) {
                writer.write_float(model.embeddings(r, c));
            }
        }
    }
    write_dense_parameters(writer, model.layers);
    return {};
}

ws::core::Result<std::unique_ptr<Model::Impl>> read_model_payload(
    BinaryReader& reader) {
    std::uint32_t architecture = 0;
    if (!reader.read_u32(architecture) || architecture > 1) {
        return fail(AiGenError::invalid_model, "unknown architecture tag");
    }
    if (architecture == 0) {
        NetworkSpec spec;
        std::uint32_t input_size = 0;
        if (!reader.read_u32(input_size)) {
            return fail(AiGenError::invalid_model, "truncated dense input size");
        }
        spec.input_size = input_size;
        WS_TRY_ASSIGN(spec.layers, read_dense_specs(reader));
        std::size_t parameters = 0;
        WS_TRY(validate_spec(spec, parameters));
        if (parameters > reader.remaining() / sizeof(float)) {
            return fail(AiGenError::invalid_model,
                        "dense parameter payload is shorter than its architecture");
        }
        WS_TRY_ASSIGN(auto model, Model::Impl::create(spec, 0));
        WS_TRY(read_dense_parameters(reader, model->layers));
        return model;
    }

    MultimodalSpec spec;
    std::uint32_t has_image = 0;
    std::uint32_t has_text = 0;
    if (!reader.read_u32(has_image) || !reader.read_u32(has_text) ||
        has_image > 1 || has_text > 1 || (has_image == 0 && has_text == 0)) {
        return fail(AiGenError::invalid_model, "invalid multimodal modality flags");
    }
    std::size_t convolution_count = 0;
    if (has_image != 0) {
        ImageEncoderSpec image;
        WS_TRY_ASSIGN(image.input, read_shape(reader));
        std::uint32_t operations = 0;
        if (!reader.read_u32(operations) ||
            operations > reader.remaining() / sizeof(std::uint32_t)) {
            return fail(AiGenError::invalid_model, "invalid image operation count");
        }
        image.layers.reserve(operations);
        for (std::uint32_t i = 0; i < operations; ++i) {
            std::uint32_t kind = 0;
            if (!reader.read_u32(kind) || kind > 1) {
                return fail(AiGenError::invalid_model, "unknown image operation tag");
            }
            if (kind == 0) {
                std::uint32_t values[8]{};
                for (auto& value : values) {
                    if (!reader.read_u32(value)) {
                        return fail(AiGenError::invalid_model,
                                    "truncated convolution descriptor");
                    }
                }
                WS_TRY_ASSIGN(auto activation, decode_activation(values[7]));
                image.layers.push_back(Conv2DSpec{
                    values[0], values[1], values[2], values[3],
                    values[4], values[5], values[6], activation});
                ++convolution_count;
            } else {
                std::uint32_t values[5]{};
                for (auto& value : values) {
                    if (!reader.read_u32(value)) {
                        return fail(AiGenError::invalid_model,
                                    "truncated pooling descriptor");
                    }
                }
                if (values[0] > 1) {
                    return fail(AiGenError::invalid_model, "unknown pooling kind");
                }
                image.layers.push_back(Pool2DSpec{
                    static_cast<PoolKind>(values[0]), values[1], values[2],
                    values[3], values[4]});
            }
        }
        spec.image = std::move(image);
    }
    if (has_text != 0) {
        std::uint32_t values[3]{};
        for (auto& value : values) {
            if (!reader.read_u32(value)) {
                return fail(AiGenError::invalid_model, "truncated text descriptor");
            }
        }
        spec.text = TextEncoderSpec{values[0], values[1], values[2]};
    }
    WS_TRY_ASSIGN(spec.trunk, read_dense_specs(reader));
    std::uint32_t output_kind = 0;
    if (!reader.read_u32(output_kind) || output_kind > 1) {
        return fail(AiGenError::invalid_model, "unknown multimodal output tag");
    }
    if (output_kind == 0) {
        std::uint32_t classes = 0;
        if (!reader.read_u32(classes)) {
            return fail(AiGenError::invalid_model, "truncated class output");
        }
        spec.output = ClassOutput{classes};
    } else {
        WS_TRY_ASSIGN(auto shape, read_shape(reader));
        spec.output = ImageOutput{shape};
    }

    // All architecture descriptors precede convolution, embedding and trunk
    // tensors, so their dimensions are known before any tensor is read.
    std::size_t parameters = 0;
    std::size_t image_encoding = 0;
    std::size_t output_size = 0;
    WS_TRY(validate_spec(spec, parameters, image_encoding, output_size));
    if (parameters > reader.remaining() / sizeof(float)) {
        return fail(AiGenError::invalid_model,
                    "multimodal parameter payload is shorter than its architecture");
    }
    WS_TRY_ASSIGN(auto model, Model::Impl::create(spec, 0));
    if (spec.image) {
        for (std::size_t i = 0; i < convolution_count; ++i) {
            auto& layer = model->conv_layers[i];
            std::uint64_t weights = 0;
            std::uint64_t biases = 0;
            if (!reader.read_u64(weights) || !reader.read_u64(biases) ||
                weights != layer.weights.rows() * layer.weights.cols() ||
                biases != layer.biases.size()) {
                return fail(AiGenError::invalid_model,
                            "convolution tensor counts do not match the architecture");
            }
            for (std::size_t r = 0; r < layer.weights.rows(); ++r) {
                for (std::size_t c = 0; c < layer.weights.cols(); ++c) {
                    if (!reader.read_float(layer.weights(r, c)) ||
                        !std::isfinite(layer.weights(r, c))) {
                        return fail(AiGenError::invalid_model,
                                    "truncated or non-finite convolution weights");
                    }
                }
            }
            for (float& bias : layer.biases) {
                if (!reader.read_float(bias) || !std::isfinite(bias)) {
                    return fail(AiGenError::invalid_model,
                                "truncated or non-finite convolution biases");
                }
            }
        }
    }
    if (spec.text) {
        std::uint64_t values = 0;
        if (!reader.read_u64(values) ||
            values != model->embeddings.rows() * model->embeddings.cols()) {
            return fail(AiGenError::invalid_model, "embedding tensor count mismatch");
        }
        for (std::size_t r = 0; r < model->embeddings.rows(); ++r) {
            for (std::size_t c = 0; c < model->embeddings.cols(); ++c) {
                if (!reader.read_float(model->embeddings(r, c)) ||
                    !std::isfinite(model->embeddings(r, c))) {
                    return fail(AiGenError::invalid_model,
                                "truncated or non-finite embeddings");
                }
            }
        }
    }
    WS_TRY(read_dense_parameters(reader, model->layers));
    return model;
}

}  // namespace detail
}  // namespace ws::ai_gen
