#include "model_impl.hpp"

#include <cmath>
#include <limits>
#include <utility>

namespace ws::ai_gen {

Model::Model(std::unique_ptr<Impl> impl) noexcept : impl_(std::move(impl)) {}
Model::~Model() = default;
Model::Model(Model&&) noexcept = default;
Model& Model::operator=(Model&&) noexcept = default;

ws::core::Result<Model> Model::create(const NetworkSpec& spec,
                                      std::uint64_t seed) {
    try {
        WS_TRY_ASSIGN(auto impl, Impl::create(spec, seed));
        return Model(std::move(impl));
    } catch (...) {
        return detail::current_exception("create model");
    }
}

ws::core::Result<std::vector<float>> Model::predict(
    std::span<const float> input) const {
    return predict_batch(input, 1);
}

ws::core::Result<std::vector<float>> Model::predict_batch(
    std::span<const float> inputs, std::size_t rows) const {
    try {
        if (!impl_) {
            return fail(AiGenError::invalid_argument, "model is moved from");
        }
        if (!std::holds_alternative<NetworkSpec>(impl_->spec)) {
            return fail(AiGenError::invalid_argument,
                        "dense prediction was requested for a multimodal model");
        }
        return impl_->predict_batch(inputs, rows);
    } catch (...) {
        return detail::current_exception("predict");
    }
}

ws::core::Result<std::vector<float>> Model::predict_batch(
    const MultimodalInputs& inputs) const {
    try {
        if (!impl_) {
            return fail(AiGenError::invalid_argument, "model is moved from");
        }
        if (!std::holds_alternative<MultimodalSpec>(impl_->spec)) {
            return fail(AiGenError::invalid_argument,
                        "multimodal prediction was requested for a dense model");
        }
        return impl_->predict_batch(inputs);
    } catch (...) {
        return detail::current_exception("predict multimodal batch");
    }
}

ws::core::Result<std::vector<std::uint32_t>> Model::predict_classes(
    const MultimodalInputs& inputs) const {
    try {
        if (!impl_) {
            return fail(AiGenError::invalid_argument, "model is moved from");
        }
        if (!std::holds_alternative<MultimodalSpec>(impl_->spec)) {
            return fail(AiGenError::invalid_argument,
                        "class prediction was requested for a dense model");
        }
        return impl_->predict_classes(inputs);
    } catch (...) {
        return detail::current_exception("predict classes");
    }
}

const NetworkSpec& Model::architecture() const noexcept {
    return std::get<NetworkSpec>(impl_->spec);
}

const Architecture& Model::spec() const noexcept {
    return impl_->spec;
}

std::size_t Model::output_size() const noexcept {
    return impl_->output_size;
}

std::size_t Model::parameter_count() const noexcept {
    return impl_->parameter_count;
}

ws::core::Result<float> mean_squared_error(
    std::span<const float> predictions, std::span<const float> targets) {
    try {
        if (predictions.empty() || predictions.size() != targets.size()) {
            return fail(AiGenError::invalid_argument,
                        "MSE needs equal, nonempty prediction/target spans");
        }
        double sum = 0.0;
        for (std::size_t i = 0; i < predictions.size(); ++i) {
            if (!std::isfinite(predictions[i]) || !std::isfinite(targets[i])) {
                return fail(AiGenError::invalid_argument,
                            "MSE values must all be finite");
            }
            const double error =
                static_cast<double>(predictions[i]) - targets[i];
            sum += error * error;
            if (!std::isfinite(sum)) {
                return fail(AiGenError::numerical_failure,
                            "MSE accumulation overflowed");
            }
        }
        const double mean = sum / static_cast<double>(predictions.size());
        if (mean > std::numeric_limits<float>::max()) {
            return fail(AiGenError::numerical_failure,
                        "MSE exceeds float range");
        }
        return static_cast<float>(mean);
    } catch (...) {
        return detail::current_exception("mean squared error");
    }
}

}  // namespace ws::ai_gen
