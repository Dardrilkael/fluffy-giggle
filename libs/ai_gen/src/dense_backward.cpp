#include "model_impl.hpp"

#include <cmath>
#include <string>

namespace ws::ai_gen::detail {

ws::core::Result<DenseGradients> backward_dense(
    const std::vector<Model::Impl::Layer>& layers,
    const Model::Impl::ForwardPass& cache,
    const ws::math::Matrix<float>& output_delta, bool needs_input_gradient) {
    using Matrix = ws::math::Matrix<float>;
    if (layers.empty() || cache.activations.size() != layers.size() + 1 ||
        cache.preactivations.size() != layers.size() ||
        output_delta.rows() != cache.activations.back().rows() ||
        output_delta.cols() != cache.activations.back().cols()) {
        return fail(AiGenError::exception, "invalid dense backward cache");
    }

    DenseGradients gradients;
    gradients.weights.reserve(layers.size());
    gradients.biases.reserve(layers.size());
    for (const auto& layer : layers) {
        gradients.weights.emplace_back(layer.weights.rows(), layer.weights.cols());
        gradients.biases.emplace_back(layer.biases.size(), 0.0F);
    }

    Matrix delta = output_delta;
    for (std::size_t l = layers.size(); l-- > 0;) {
        const auto& layer = layers[l];
        gradients.weights[l] = cache.activations[l].transpose() * delta;
        for (std::size_t r = 0; r < delta.rows(); ++r) {
            for (std::size_t c = 0; c < delta.cols(); ++c) {
                gradients.biases[l][c] += delta(r, c);
                if (!std::isfinite(gradients.biases[l][c])) {
                    return fail(AiGenError::numerical_failure,
                                "non-finite dense bias gradient");
                }
            }
        }
        for (std::size_t r = 0; r < gradients.weights[l].rows(); ++r) {
            for (std::size_t c = 0; c < gradients.weights[l].cols(); ++c) {
                if (!std::isfinite(gradients.weights[l](r, c))) {
                    return fail(AiGenError::numerical_failure,
                                "non-finite dense weight gradient");
                }
            }
        }

        if (l > 0 || needs_input_gradient) {
            Matrix previous = delta * layer.weights.transpose();
            for (std::size_t r = 0; r < previous.rows(); ++r) {
                for (std::size_t c = 0; c < previous.cols(); ++c) {
                    if (l > 0) {
                        previous(r, c) *= activation_derivative(
                            layers[l - 1].activation,
                            cache.preactivations[l - 1](r, c),
                            cache.activations[l](r, c));
                    }
                    if (!std::isfinite(previous(r, c))) {
                        return fail(AiGenError::numerical_failure,
                                    "non-finite dense input gradient");
                    }
                }
            }
            if (l == 0) {
                gradients.input = std::move(previous);
            } else {
                delta = std::move(previous);
            }
        }
    }
    return gradients;
}

}  // namespace ws::ai_gen::detail
