#include "model_impl.hpp"

#include <algorithm>
#include <cmath>

namespace ws::ai_gen {

using Matrix = ws::math::Matrix<float>;

ws::core::Result<float> Model::Impl::dataset_loss(
    const MultimodalDataset& dataset) const {
    const auto* multimodal = std::get_if<MultimodalSpec>(&spec);
    if (multimodal == nullptr) {
        return fail(AiGenError::exception, "multimodal loss on a dense model");
    }
    constexpr std::size_t kEvaluationBatch = 256;
    std::size_t input_volume = 0;
    if (multimodal->image) {
        (void)detail::image_volume(multimodal->image->input, input_volume);
    }
    double sum = 0.0;
    for (std::size_t first = 0; first < dataset.inputs.rows;
         first += kEvaluationBatch) {
        const std::size_t rows =
            std::min(kEvaluationBatch, dataset.inputs.rows - first);
        MultimodalInputs batch;
        batch.rows = rows;
        if (multimodal->image) {
            const auto begin = dataset.inputs.images.begin() +
                               static_cast<std::ptrdiff_t>(first * input_volume);
            batch.images.assign(begin, begin + static_cast<std::ptrdiff_t>(
                                                  rows * input_volume));
        }
        if (multimodal->text) {
            const std::size_t length = multimodal->text->sequence_length;
            const auto begin = dataset.inputs.tokens.begin() +
                               static_cast<std::ptrdiff_t>(first * length);
            batch.tokens.assign(begin,
                                begin + static_cast<std::ptrdiff_t>(rows * length));
        }
        MultimodalForwardPass cache;
        WS_TRY_ASSIGN(auto output, forward_multimodal(batch, &cache));
        if (const auto* classes = std::get_if<ClassOutput>(&multimodal->output)) {
            (void)classes;
            const Matrix& logits = cache.trunk.preactivations.back();
            for (std::size_t r = 0; r < rows; ++r) {
                double maximum = logits(r, 0);
                for (std::size_t c = 1; c < logits.cols(); ++c) {
                    maximum = std::max(maximum, static_cast<double>(logits(r, c)));
                }
                double exponential_sum = 0.0;
                for (std::size_t c = 0; c < logits.cols(); ++c) {
                    exponential_sum +=
                        std::exp(static_cast<double>(logits(r, c)) - maximum);
                }
                const double loss = maximum + std::log(exponential_sum) -
                                    logits(r, dataset.class_targets[first + r]);
                sum += loss;
                if (!std::isfinite(sum)) {
                    return fail(AiGenError::numerical_failure,
                                "cross-entropy accumulation overflowed");
                }
            }
        } else {
            for (std::size_t r = 0; r < rows; ++r) {
                for (std::size_t c = 0; c < output.cols(); ++c) {
                    const double error = static_cast<double>(output(r, c)) -
                                         dataset.image_targets[(first + r) * output_size + c];
                    sum += error * error;
                    if (!std::isfinite(sum)) {
                        return fail(AiGenError::numerical_failure,
                                    "image loss accumulation overflowed");
                    }
                }
            }
        }
    }
    const double divisor = std::holds_alternative<ClassOutput>(multimodal->output)
                               ? static_cast<double>(dataset.inputs.rows)
                               : static_cast<double>(dataset.inputs.rows) * output_size;
    const double loss = sum / divisor;
    if (!std::isfinite(loss) || loss > std::numeric_limits<float>::max()) {
        return fail(AiGenError::numerical_failure, "loss exceeds finite float range");
    }
    return static_cast<float>(loss);
}

namespace detail {

ws::core::Result<MultimodalGradients> backward_multimodal(
    const Model::Impl& model, const MultimodalInputs& inputs,
    const Model::Impl::MultimodalForwardPass& cache,
    const ws::math::Matrix<float>& output_delta) {
    const auto* spec = std::get_if<MultimodalSpec>(&model.spec);
    if (spec == nullptr) {
        return fail(AiGenError::exception, "multimodal backward on a dense model");
    }
    MultimodalGradients gradients;
    WS_TRY_ASSIGN(gradients.trunk,
                  backward_dense(model.layers, cache.trunk, output_delta, true));
    if (gradients.trunk.input.rows() != inputs.rows ||
        gradients.trunk.input.cols() != model.image_encoding_size +
            (spec->text ? spec->text->embedding_size : 0)) {
        return fail(AiGenError::exception, "hybrid input gradient shape mismatch");
    }

    if (spec->image) {
        std::size_t volume = 0;
        if (!image_volume(spec->image->input, volume)) {
            return fail(AiGenError::exception, "invalid image input shape");
        }
        Matrix image_gradient(inputs.rows, model.image_encoding_size);
        for (std::size_t r = 0; r < inputs.rows; ++r) {
            for (std::size_t c = 0; c < model.image_encoding_size; ++c) {
                image_gradient(r, c) = gradients.trunk.input(r, c);
            }
        }
        WS_TRY(backward_image(*spec, model.conv_layers, inputs, cache,
                              image_gradient, gradients));
    }
    if (spec->text) {
        const auto& text = *spec->text;
        Matrix embedding_gradient(text.vocabulary_size, text.embedding_size);
        const float scale = 1.0F / static_cast<float>(text.sequence_length);
        for (std::size_t b = 0; b < inputs.rows; ++b) {
            for (std::size_t position = 0; position < text.sequence_length; ++position) {
                const std::uint32_t token =
                    inputs.tokens[b * text.sequence_length + position];
                for (std::size_t e = 0; e < text.embedding_size; ++e) {
                    embedding_gradient(token, e) +=
                        gradients.trunk.input(b, model.image_encoding_size + e) * scale;
                    if (!std::isfinite(embedding_gradient(token, e))) {
                        return fail(AiGenError::numerical_failure,
                                    "non-finite embedding gradient");
                    }
                }
            }
        }
        gradients.embeddings = std::move(embedding_gradient);
    }
    return gradients;
}

}  // namespace detail
}  // namespace ws::ai_gen
