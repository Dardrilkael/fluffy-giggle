#include "binary.hpp"
#include "sha256.hpp"

namespace ws::ai_gen::detail {
namespace {

void write_shape(BinaryWriter& writer, const ImageShape& shape) {
    writer.write_u32(static_cast<std::uint32_t>(shape.channels));
    writer.write_u32(static_cast<std::uint32_t>(shape.height));
    writer.write_u32(static_cast<std::uint32_t>(shape.width));
}

void write_layers(BinaryWriter& writer, const std::vector<LayerSpec>& layers) {
    writer.write_u32(static_cast<std::uint32_t>(layers.size()));
    for (const LayerSpec& layer : layers) {
        writer.write_u32(static_cast<std::uint32_t>(layer.units));
        writer.write_u32(static_cast<std::uint32_t>(layer.activation));
    }
}

void write_architecture(BinaryWriter& writer, const Architecture& architecture) {
    if (const auto* dense = std::get_if<NetworkSpec>(&architecture)) {
        writer.write_u32(0);
        writer.write_u32(static_cast<std::uint32_t>(dense->input_size));
        write_layers(writer, dense->layers);
        return;
    }
    const auto& spec = std::get<MultimodalSpec>(architecture);
    writer.write_u32(1);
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
    }
    if (spec.text) {
        writer.write_u32(static_cast<std::uint32_t>(spec.text->vocabulary_size));
        writer.write_u32(static_cast<std::uint32_t>(spec.text->sequence_length));
        writer.write_u32(static_cast<std::uint32_t>(spec.text->embedding_size));
    }
    write_layers(writer, spec.trunk);
    if (const auto* classes = std::get_if<ClassOutput>(&spec.output)) {
        writer.write_u32(0);
        writer.write_u32(static_cast<std::uint32_t>(classes->classes));
    } else {
        writer.write_u32(1);
        write_shape(writer, std::get<ImageOutput>(spec.output).shape);
    }
}

}  // namespace

ws::core::Result<std::array<std::uint8_t, 32>> data_fingerprint(
    const TrainingData& data, const Architecture& architecture) {
    BinaryWriter writer;
    writer.write_u32(1);  // Canonical dataset-fingerprint schema.
    write_architecture(writer, architecture);
    if (const auto* dense = std::get_if<Dataset>(&data)) {
        writer.write_u32(0);
        writer.write_size(dense->rows);
        writer.write_size(dense->input_size);
        writer.write_size(dense->output_size);
        for (std::size_t row = 0; row < dense->rows; ++row) {
            for (std::size_t c = 0; c < dense->input_size; ++c) {
                writer.write_float(dense->inputs[row * dense->input_size + c]);
            }
            for (std::size_t c = 0; c < dense->output_size; ++c) {
                writer.write_float(dense->targets[row * dense->output_size + c]);
            }
        }
    } else {
        const auto& dataset = std::get<MultimodalDataset>(data);
        const auto& spec = std::get<MultimodalSpec>(architecture);
        writer.write_u32(1);
        writer.write_size(dataset.inputs.rows);
        std::size_t image_width = 0;
        if (spec.image && !image_volume(spec.image->input, image_width)) {
            return fail(AiGenError::invalid_argument, "image fingerprint width overflow");
        }
        const std::size_t token_width = spec.text ? spec.text->sequence_length : 0;
        writer.write_size(image_width);
        writer.write_size(token_width);
        writer.write_size(dataset.class_targets.size());
        writer.write_size(dataset.image_targets.size());
        std::size_t target_width = 0;
        if (dataset.class_targets.empty() &&
            !image_volume(std::get<ImageOutput>(spec.output).shape, target_width)) {
            return fail(AiGenError::invalid_argument, "target fingerprint width overflow");
        }
        for (std::size_t row = 0; row < dataset.inputs.rows; ++row) {
            for (std::size_t c = 0; c < image_width; ++c) {
                writer.write_float(dataset.inputs.images[row * image_width + c]);
            }
            for (std::size_t c = 0; c < token_width; ++c) {
                writer.write_u32(dataset.inputs.tokens[row * token_width + c]);
            }
            if (!dataset.class_targets.empty()) {
                writer.write_u32(dataset.class_targets[row]);
            } else {
                for (std::size_t c = 0; c < target_width; ++c) {
                    writer.write_float(dataset.image_targets[row * target_width + c]);
                }
            }
        }
    }
    return sha256(writer.bytes);
}

}  // namespace ws::ai_gen::detail
