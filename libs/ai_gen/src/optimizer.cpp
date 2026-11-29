#include "model_impl.hpp"

#include <cmath>
#include <string>

namespace ws::ai_gen {
namespace {

using Matrix = ws::math::Matrix<float>;

bool update_parameter(float& parameter, float gradient,
                      const TrainingOptions& options, float* first,
                      float* second, double first_correction,
                      double second_correction) noexcept {
    if (!std::isfinite(gradient)) return false;
    switch (options.optimizer) {
        case Optimizer::sgd:
            parameter -= options.learning_rate * gradient;
            break;
        case Optimizer::adam:
            if (first == nullptr || second == nullptr) return false;
            *first = options.adam_beta1 * *first +
                     (1.0F - options.adam_beta1) * gradient;
            *second = options.adam_beta2 * *second +
                      (1.0F - options.adam_beta2) * gradient * gradient;
            if (!std::isfinite(*first) || !std::isfinite(*second)) return false;
            parameter = static_cast<float>(
                static_cast<double>(parameter) -
                static_cast<double>(options.learning_rate) *
                    (static_cast<double>(*first) / first_correction) /
                    (std::sqrt(static_cast<double>(*second) / second_correction) +
                     static_cast<double>(options.adam_epsilon)));
            break;
        default:
            return false;
    }
    return std::isfinite(parameter);
}

struct Corrections {
    double first = 1.0;
    double second = 1.0;
};

ws::core::Result<Corrections> corrections(const TrainingOptions& options,
                                          std::uint64_t timestep) {
    if (timestep == 0) {
        return fail(AiGenError::exception, "optimizer update used timestep zero");
    }
    Corrections result;
    if (options.optimizer == Optimizer::adam) {
        result.first = 1.0 - std::pow(static_cast<double>(options.adam_beta1),
                                     static_cast<double>(timestep));
        result.second = 1.0 - std::pow(static_cast<double>(options.adam_beta2),
                                      static_cast<double>(timestep));
        if (!(result.first > 0.0) || !(result.second > 0.0) ||
            !std::isfinite(result.first) || !std::isfinite(result.second)) {
            return fail(AiGenError::numerical_failure,
                        "Adam bias correction is not finite and positive");
        }
    }
    return result;
}

ws::core::Status update_matrix(Matrix& parameters, const Matrix& gradients,
                               AdamLayer* moments, const TrainingOptions& options,
                               const Corrections& correction,
                               std::string_view description) {
    if (parameters.rows() != gradients.rows() ||
        parameters.cols() != gradients.cols()) {
        return fail(AiGenError::exception,
                    std::string{description} + " gradient shape mismatch");
    }
    for (std::size_t r = 0; r < parameters.rows(); ++r) {
        for (std::size_t c = 0; c < parameters.cols(); ++c) {
            float* first = nullptr;
            float* second = nullptr;
            if (options.optimizer == Optimizer::adam) {
                if (moments == nullptr) {
                    return fail(AiGenError::exception, "missing Adam matrix moments");
                }
                Matrix& first_matrix = moments->weight_first;
                Matrix& second_matrix = moments->weight_second;
                if (first_matrix.rows() != parameters.rows() ||
                    first_matrix.cols() != parameters.cols() ||
                    second_matrix.rows() != parameters.rows() ||
                    second_matrix.cols() != parameters.cols()) {
                    return fail(AiGenError::invalid_checkpoint,
                                "Adam matrix moment shape mismatch");
                }
                first = &first_matrix(r, c);
                second = &second_matrix(r, c);
            }
            if (!update_parameter(parameters(r, c), gradients(r, c), options,
                                  first, second, correction.first,
                                  correction.second)) {
                return fail(AiGenError::numerical_failure,
                            "non-finite " + std::string{description} + " update");
            }
        }
    }
    return {};
}

ws::core::Status update_vector(std::vector<float>& parameters,
                               const std::vector<float>& gradients,
                               std::vector<float>* first_moments,
                               std::vector<float>* second_moments,
                               const TrainingOptions& options,
                               const Corrections& correction,
                               std::string_view description) {
    if (parameters.size() != gradients.size()) {
        return fail(AiGenError::exception,
                    std::string{description} + " gradient shape mismatch");
    }
    for (std::size_t i = 0; i < parameters.size(); ++i) {
        float* first = nullptr;
        float* second = nullptr;
        if (options.optimizer == Optimizer::adam) {
            if (first_moments == nullptr || second_moments == nullptr ||
                first_moments->size() != parameters.size() ||
                second_moments->size() != parameters.size()) {
                return fail(AiGenError::invalid_checkpoint,
                            "Adam vector moment shape mismatch");
            }
            first = &(*first_moments)[i];
            second = &(*second_moments)[i];
        }
        if (!update_parameter(parameters[i], gradients[i], options, first,
                              second, correction.first, correction.second)) {
            return fail(AiGenError::numerical_failure,
                        "non-finite " + std::string{description} + " update");
        }
    }
    return {};
}

}  // namespace

namespace detail {

ws::core::Result<OptimizerState> make_optimizer_state(
    const Model::Impl& model, Optimizer optimizer) {
    OptimizerState state;
    if (optimizer == Optimizer::sgd) return state;
    if (optimizer != Optimizer::adam) {
        return fail(AiGenError::invalid_argument, "unknown optimizer");
    }
    const auto zero_layers = [](const auto& layers) {
        std::vector<AdamLayer> result(layers.size());
        for (std::size_t i = 0; i < layers.size(); ++i) {
            result[i].weight_first = Matrix::zeros(layers[i].weights.rows(),
                                                   layers[i].weights.cols());
            result[i].weight_second = Matrix::zeros(layers[i].weights.rows(),
                                                    layers[i].weights.cols());
            result[i].bias_first.assign(layers[i].biases.size(), 0.0F);
            result[i].bias_second.assign(layers[i].biases.size(), 0.0F);
        }
        return result;
    };
    state.dense = zero_layers(model.layers);
    state.convolution = zero_layers(model.conv_layers);
    if (model.embeddings.rows() != 0) {
        state.embedding_first = Matrix::zeros(model.embeddings.rows(),
                                              model.embeddings.cols());
        state.embedding_second = Matrix::zeros(model.embeddings.rows(),
                                               model.embeddings.cols());
    }
    return state;
}

ws::core::Status apply_dense_gradients(
    Model::Impl& model, const DenseGradients& gradients,
    OptimizerState& optimizer, const TrainingOptions& options,
    std::uint64_t timestep) {
    if (gradients.weights.size() != model.layers.size() ||
        gradients.biases.size() != model.layers.size() ||
        (options.optimizer == Optimizer::adam &&
         optimizer.dense.size() != model.layers.size())) {
        return fail(AiGenError::exception, "dense optimizer storage mismatch");
    }
    WS_TRY_ASSIGN(const auto correction, corrections(options, timestep));
    for (std::size_t l = 0; l < model.layers.size(); ++l) {
        AdamLayer* moments = options.optimizer == Optimizer::adam
                                 ? &optimizer.dense[l]
                                 : nullptr;
        WS_TRY(update_matrix(model.layers[l].weights, gradients.weights[l],
                             moments, options, correction, "dense weight"));
        WS_TRY(update_vector(
            model.layers[l].biases, gradients.biases[l],
            moments != nullptr ? &moments->bias_first : nullptr,
            moments != nullptr ? &moments->bias_second : nullptr,
            options, correction, "dense bias"));
    }
    return {};
}

ws::core::Status apply_multimodal_gradients(
    Model::Impl& model, const MultimodalGradients& gradients,
    OptimizerState& optimizer, const TrainingOptions& options,
    std::uint64_t timestep) {
    WS_TRY(apply_dense_gradients(model, gradients.trunk, optimizer, options,
                                 timestep));
    if (gradients.conv_weights.size() != model.conv_layers.size() ||
        gradients.conv_biases.size() != model.conv_layers.size() ||
        (options.optimizer == Optimizer::adam &&
         optimizer.convolution.size() != model.conv_layers.size())) {
        return fail(AiGenError::exception, "convolution optimizer storage mismatch");
    }
    WS_TRY_ASSIGN(const auto correction, corrections(options, timestep));
    for (std::size_t l = 0; l < model.conv_layers.size(); ++l) {
        AdamLayer* moments = options.optimizer == Optimizer::adam
                                 ? &optimizer.convolution[l]
                                 : nullptr;
        WS_TRY(update_matrix(model.conv_layers[l].weights,
                             gradients.conv_weights[l], moments, options,
                             correction, "convolution weight"));
        WS_TRY(update_vector(
            model.conv_layers[l].biases, gradients.conv_biases[l],
            moments != nullptr ? &moments->bias_first : nullptr,
            moments != nullptr ? &moments->bias_second : nullptr,
            options, correction, "convolution bias"));
    }
    if (model.embeddings.rows() != 0) {
        if (gradients.embeddings.rows() != model.embeddings.rows() ||
            gradients.embeddings.cols() != model.embeddings.cols()) {
            return fail(AiGenError::exception, "embedding gradient shape mismatch");
        }
        // Matrix moments use the same elementwise update rule as dense weights;
        // a temporary AdamLayer keeps that implementation in one place.
        AdamLayer embedding_moments;
        if (options.optimizer == Optimizer::adam) {
            embedding_moments.weight_first = std::move(optimizer.embedding_first);
            embedding_moments.weight_second = std::move(optimizer.embedding_second);
        }
        WS_TRY(update_matrix(model.embeddings, gradients.embeddings,
                             options.optimizer == Optimizer::adam
                                 ? &embedding_moments
                                 : nullptr,
                             options, correction, "embedding"));
        if (options.optimizer == Optimizer::adam) {
            optimizer.embedding_first = std::move(embedding_moments.weight_first);
            optimizer.embedding_second = std::move(embedding_moments.weight_second);
        }
    } else if (gradients.embeddings.rows() != 0) {
        return fail(AiGenError::exception, "unexpected embedding gradients");
    }
    return {};
}

}  // namespace detail
}  // namespace ws::ai_gen
