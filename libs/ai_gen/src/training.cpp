#include "model_impl.hpp"

#include <algorithm>
#include <cmath>

namespace ws::ai_gen {

ws::core::Result<float> Model::Impl::dataset_loss(
    const Dataset& dataset) const {
    constexpr std::size_t kEvaluationBatch = 1024;
    double sum = 0.0;
    for (std::size_t first = 0; first < dataset.rows;
         first += kEvaluationBatch) {
        const std::size_t rows =
            std::min(kEvaluationBatch, dataset.rows - first);
        const std::size_t input_offset = first * dataset.input_size;
        const std::size_t input_count = rows * dataset.input_size;
        const std::size_t target_offset = first * dataset.output_size;
        WS_TRY_ASSIGN(auto output,
                      forward(std::span<const float>(
                                  dataset.inputs.data() + input_offset,
                                  input_count),
                              rows, nullptr));
        for (std::size_t r = 0; r < rows; ++r) {
            for (std::size_t c = 0; c < dataset.output_size; ++c) {
                const double error =
                    static_cast<double>(output(r, c)) -
                    dataset.targets[target_offset + r * dataset.output_size + c];
                sum += error * error;
                if (!std::isfinite(sum)) {
                    return fail(AiGenError::numerical_failure,
                                "loss accumulation overflowed");
                }
            }
        }
    }
    const double count = static_cast<double>(dataset.rows) *
                         static_cast<double>(dataset.output_size);
    const double loss = sum / count;
    if (!std::isfinite(loss) ||
        loss > std::numeric_limits<float>::max()) {
        return fail(AiGenError::numerical_failure,
                    "loss exceeds finite float range");
    }
    return static_cast<float>(loss);
}

}  // namespace ws::ai_gen
