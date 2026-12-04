#include <ws/ai_gen/ai_gen.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <exception>
#include <new>
#include <string>

#include "model_impl.hpp"

namespace ws::ai_gen {

std::string_view activation_name(Activation activation) noexcept {
    switch (activation) {
        case Activation::linear: return "linear";
        case Activation::relu: return "relu";
        case Activation::sigmoid: return "sigmoid";
        case Activation::tanh: return "tanh";
    }
    return "unknown";
}

ws::core::Result<Activation> parse_activation(std::string_view name) {
    try {
        std::string lowered{name};
        std::transform(lowered.begin(), lowered.end(), lowered.begin(),
                       [](unsigned char c) {
                           return static_cast<char>(std::tolower(c));
                       });
        if (lowered == "linear") return Activation::linear;
        if (lowered == "relu") return Activation::relu;
        if (lowered == "sigmoid") return Activation::sigmoid;
        if (lowered == "tanh") return Activation::tanh;
        return fail(AiGenError::invalid_argument,
                    "unknown activation '" + std::string{name} +
                        "' (expected linear, relu, sigmoid or tanh)");
    } catch (...) {
        return detail::current_exception("parse activation");
    }
}

namespace detail {

float activate(Activation activation, float value) noexcept {
    switch (activation) {
        case Activation::linear:
            return value;
        case Activation::relu:
            return value > 0.0F ? value : 0.0F;
        case Activation::sigmoid: {
            // Branch before exp: large-magnitude inputs never overflow exp.
            if (value >= 0.0F) {
                return 1.0F / (1.0F + std::exp(-value));
            }
            const float e = std::exp(value);
            return e / (1.0F + e);
        }
        case Activation::tanh:
            return std::tanh(value);
    }
    return std::numeric_limits<float>::quiet_NaN();
}

float activation_derivative(Activation activation, float z,
                            float activated) noexcept {
    switch (activation) {
        case Activation::linear: return 1.0F;
        case Activation::relu: return z > 0.0F ? 1.0F : 0.0F;
        case Activation::sigmoid: return activated * (1.0F - activated);
        case Activation::tanh: return 1.0F - activated * activated;
    }
    return std::numeric_limits<float>::quiet_NaN();
}

ws::core::unexpected<ws::core::Error> current_exception(
    std::string_view operation) {
    try {
        throw;
    } catch (const std::bad_alloc&) {
        return fail(AiGenError::out_of_memory,
                    std::string{operation} + ": allocation failed");
    } catch (const std::exception& e) {
        return fail(AiGenError::exception,
                    std::string{operation} + ": " + e.what());
    } catch (...) {
        return fail(AiGenError::exception,
                    std::string{operation} + ": unknown exception");
    }
}

}  // namespace detail
}  // namespace ws::ai_gen
