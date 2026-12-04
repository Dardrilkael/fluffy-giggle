#include "model_impl.hpp"

#include <cmath>
#include <random>
#include <string>

namespace ws::ai_gen {
namespace detail {

ws::core::Result<ws::math::Matrix<float>> forward_dense_layers(
    const std::vector<Model::Impl::Layer>& layers,
    ws::math::Matrix<float> current, Model::Impl::ForwardPass* cache) {
    using Matrix = ws::math::Matrix<float>;
    if (cache != nullptr) {
        cache->activations.clear();
        cache->preactivations.clear();
        cache->activations.reserve(layers.size() + 1);
        cache->preactivations.reserve(layers.size());
        cache->activations.push_back(current);
    }
    for (std::size_t l = 0; l < layers.size(); ++l) {
        const Model::Impl::Layer& layer = layers[l];
        if (current.cols() != layer.weights.rows() ||
            layer.weights.cols() != layer.biases.size()) {
            return fail(AiGenError::invalid_model,
                        "dense layer tensor dimensions disagree");
        }
        Matrix z = current * layer.weights;
        Matrix activated(z.rows(), z.cols());
        for (std::size_t r = 0; r < z.rows(); ++r) {
            for (std::size_t c = 0; c < z.cols(); ++c) {
                z(r, c) += layer.biases[c];
                if (!std::isfinite(z(r, c))) {
                    return fail(AiGenError::numerical_failure,
                                "non-finite preactivation in dense layer " +
                                    std::to_string(l));
                }
                activated(r, c) = activate(layer.activation, z(r, c));
                if (!std::isfinite(activated(r, c))) {
                    return fail(AiGenError::numerical_failure,
                                "non-finite activation in dense layer " +
                                    std::to_string(l));
                }
            }
        }
        if (cache != nullptr) {
            cache->preactivations.push_back(std::move(z));
            cache->activations.push_back(activated);
        }
        current = std::move(activated);
    }
    return current;
}

}  // namespace detail

ws::core::Result<std::unique_ptr<Model::Impl>> Model::Impl::create(
    const NetworkSpec& network_spec, std::uint64_t seed) {
    std::size_t count = 0;
    WS_TRY(detail::validate_spec(network_spec, count));

    auto impl = std::make_unique<Impl>();
    impl->spec = network_spec;
    impl->parameter_count = count;
    impl->output_size = network_spec.layers.back().units;
    impl->layers.reserve(network_spec.layers.size());
    std::mt19937_64 rng(seed);

    std::size_t previous = network_spec.input_size;
    for (const LayerSpec& layer_spec : network_spec.layers) {
        Layer layer;
        layer.activation = layer_spec.activation;
        layer.weights = Matrix(previous, layer_spec.units);
        layer.biases.assign(layer_spec.units, 0.0F);
        const float limit = std::sqrt(
            6.0F / static_cast<float>(previous + layer_spec.units));
        std::uniform_real_distribution<float> distribution(-limit, limit);
        for (std::size_t r = 0; r < previous; ++r) {
            for (std::size_t c = 0; c < layer_spec.units; ++c) {
                layer.weights(r, c) = distribution(rng);
            }
        }
        impl->layers.push_back(std::move(layer));
        previous = layer_spec.units;
    }
    return impl;
}

ws::core::Result<Model::Impl::Matrix> Model::Impl::forward(
    std::span<const float> inputs, std::size_t rows,
    ForwardPass* cache) const {
    const auto* network = std::get_if<NetworkSpec>(&spec);
    if (network == nullptr) {
        return fail(AiGenError::invalid_argument,
                    "dense forward called for a multimodal model");
    }
    if (rows == 0) {
        return fail(AiGenError::invalid_argument,
                    "forward batch must contain at least one row");
    }
    std::size_t expected = 0;
    if (!detail::checked_multiply(rows, network->input_size, expected) ||
        inputs.size() != expected) {
        return fail(AiGenError::invalid_argument,
                    "input storage does not match rows * network input size");
    }
    Matrix current(rows, network->input_size);
    for (std::size_t r = 0; r < rows; ++r) {
        for (std::size_t c = 0; c < network->input_size; ++c) {
            current(r, c) = inputs[r * network->input_size + c];
        }
    }
    return detail::forward_dense_layers(layers, std::move(current), cache);
}

ws::core::Result<std::vector<float>> Model::Impl::predict_batch(
    std::span<const float> inputs, std::size_t rows) const {
    if (rows == 0) {
        if (!inputs.empty()) {
            return fail(AiGenError::invalid_argument,
                        "an empty batch cannot have input values");
        }
        return std::vector<float>{};
    }
    WS_TRY_ASSIGN(auto output, forward(inputs, rows, nullptr));
    const std::size_t count = output.rows() * output.cols();
    return std::vector<float>(output.data(), output.data() + count);
}

}  // namespace ws::ai_gen
