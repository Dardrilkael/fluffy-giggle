#pragma once

#include <ws/ai_gen/ai_gen.hpp>
#include <ws/math/matrix.hpp>

#include <array>
#include <cstddef>
#include <limits>
#include <memory>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ws::ai_gen::detail {

[[nodiscard]] inline bool checked_add(std::size_t a, std::size_t b,
                                      std::size_t& out) noexcept {
    if (a > std::numeric_limits<std::size_t>::max() - b) {
        return false;
    }
    out = a + b;
    return true;
}

[[nodiscard]] inline bool checked_multiply(std::size_t a, std::size_t b,
                                           std::size_t& out) noexcept {
    if (a != 0 && b > std::numeric_limits<std::size_t>::max() / a) {
        return false;
    }
    out = a * b;
    return true;
}

[[nodiscard]] inline bool image_volume(const ImageShape& shape,
                                       std::size_t& volume) noexcept {
    std::size_t plane = 0;
    return checked_multiply(shape.height, shape.width, plane) &&
           checked_multiply(shape.channels, plane, volume);
}

class BinaryReader;
class BinaryWriter;

[[nodiscard]] ws::core::Status validate_spec(const NetworkSpec& spec,
                                             std::size_t& parameter_count);
[[nodiscard]] ws::core::Status validate_spec(
    const MultimodalSpec& spec, std::size_t& parameter_count,
    std::size_t& image_encoding_size, std::size_t& output_size);
[[nodiscard]] ws::core::Status validate_options(const TrainingOptions& options);
[[nodiscard]] ws::core::Status validate_data(const Dataset& dataset,
                                             const NetworkSpec& spec);
[[nodiscard]] ws::core::Status validate_data(const MultimodalDataset& dataset,
                                             const MultimodalSpec& spec,
                                             std::size_t output_size);
[[nodiscard]] ws::core::Status validate_inputs(const MultimodalInputs& inputs,
                                               const MultimodalSpec& spec);
[[nodiscard]] float activate(Activation activation, float value) noexcept;
[[nodiscard]] float activation_derivative(Activation activation, float z,
                                          float activated) noexcept;
[[nodiscard]] ws::core::unexpected<ws::core::Error> current_exception(
    std::string_view operation);

[[nodiscard]] ws::core::Result<std::vector<std::uint8_t>> read_binary_file(
    const std::filesystem::path& path, std::uintmax_t maximum_size,
    std::string_view description);
[[nodiscard]] ws::core::Status atomic_write_file(
    const std::filesystem::path& path, std::span<const std::uint8_t> bytes);
[[nodiscard]] ws::core::Result<std::array<std::uint8_t, 32>> data_fingerprint(
    const TrainingData& data, const Architecture& architecture);

}  // namespace ws::ai_gen::detail

namespace ws::ai_gen {

// Pimpl definition shared by implementation TUs. No public header sees Matrix
// or these cached training shapes.
struct Model::Impl {
    using Matrix = ws::math::Matrix<float>;

    struct Layer {
        Activation activation = Activation::linear;
        Matrix weights;  // Previous units x units, input-major row-major.
        std::vector<float> biases;
    };

    struct ConvLayer {
        Activation activation = Activation::relu;
        Matrix weights;  // (in_c*kernel_h*kernel_w) x output_channels.
        std::vector<float> biases;
    };

    struct ForwardPass {
        // activations[0] is the input; activations[l + 1] follows layer l.
        std::vector<Matrix> activations;
        std::vector<Matrix> preactivations;
    };

    struct ImageLayerPass {
        ImageShape input_shape;
        ImageShape output_shape;
        Matrix input;          // Batch x flat NCHW input.
        Matrix preactivations; // Conv patches x output channels.
        Matrix columns;        // Conv im2col patches.
        std::vector<std::size_t> pool_indices;
    };

    struct MultimodalForwardPass {
        std::vector<ImageLayerPass> image_layers;
        Matrix image_flat;
        Matrix text_pooled;
        ForwardPass trunk;
    };

    Architecture spec;
    std::vector<Layer> layers;      // Dense network or multimodal trunk.
    std::vector<ConvLayer> conv_layers;
    Matrix embeddings;              // Vocabulary x embedding width.
    std::size_t parameter_count = 0;
    std::size_t image_encoding_size = 0;
    std::size_t output_size = 0;

    [[nodiscard]] static ws::core::Result<std::unique_ptr<Impl>> create(
        const NetworkSpec& network_spec, std::uint64_t seed);
    [[nodiscard]] static ws::core::Result<std::unique_ptr<Impl>> create(
        const MultimodalSpec& multimodal_spec, std::uint64_t seed);
    [[nodiscard]] static ws::core::Result<std::unique_ptr<Impl>> load(
        const std::filesystem::path& path);

    [[nodiscard]] ws::core::Result<Matrix> forward(
        std::span<const float> inputs, std::size_t rows,
        ForwardPass* cache) const;
    [[nodiscard]] ws::core::Result<Matrix> forward_multimodal(
        const MultimodalInputs& inputs, MultimodalForwardPass* cache) const;
    [[nodiscard]] ws::core::Result<float> dataset_loss(
        const Dataset& dataset) const;
    [[nodiscard]] ws::core::Result<float> dataset_loss(
        const MultimodalDataset& dataset) const;

    [[nodiscard]] ws::core::Result<std::vector<float>> predict_batch(
        std::span<const float> inputs, std::size_t rows) const;
    [[nodiscard]] ws::core::Result<std::vector<float>> predict_batch(
        const MultimodalInputs& inputs) const;
    [[nodiscard]] ws::core::Result<std::vector<std::uint32_t>> predict_classes(
        const MultimodalInputs& inputs) const;
    [[nodiscard]] ws::core::Status save(
        const std::filesystem::path& path) const;
};

struct DenseGradients {
    std::vector<ws::math::Matrix<float>> weights;
    std::vector<std::vector<float>> biases;
    ws::math::Matrix<float> input;
};

struct MultimodalGradients {
    DenseGradients trunk;
    std::vector<ws::math::Matrix<float>> conv_weights;
    std::vector<std::vector<float>> conv_biases;
    ws::math::Matrix<float> embeddings;
};

struct AdamLayer {
    ws::math::Matrix<float> weight_first;
    ws::math::Matrix<float> weight_second;
    std::vector<float> bias_first;
    std::vector<float> bias_second;
};

struct OptimizerState {
    std::vector<AdamLayer> dense;
    std::vector<AdamLayer> convolution;
    ws::math::Matrix<float> embedding_first;
    ws::math::Matrix<float> embedding_second;
};

namespace detail {

[[nodiscard]] ws::core::Result<ws::math::Matrix<float>> forward_dense_layers(
    const std::vector<Model::Impl::Layer>& layers,
    ws::math::Matrix<float> current, Model::Impl::ForwardPass* cache);
[[nodiscard]] ws::core::Result<DenseGradients> backward_dense(
    const std::vector<Model::Impl::Layer>& layers,
    const Model::Impl::ForwardPass& cache,
    const ws::math::Matrix<float>& output_delta, bool needs_input_gradient);
[[nodiscard]] ws::core::Result<ws::math::Matrix<float>> forward_image(
    const MultimodalSpec& spec, const std::vector<Model::Impl::ConvLayer>& layers,
    const MultimodalInputs& inputs, Model::Impl::MultimodalForwardPass& cache);
[[nodiscard]] ws::core::Status backward_image(
    const MultimodalSpec& spec, const std::vector<Model::Impl::ConvLayer>& layers,
    const MultimodalInputs& inputs, const Model::Impl::MultimodalForwardPass& cache,
    const ws::math::Matrix<float>& output_gradient,
    MultimodalGradients& gradients);
[[nodiscard]] ws::core::Result<MultimodalGradients> backward_multimodal(
    const Model::Impl& model, const MultimodalInputs& inputs,
    const Model::Impl::MultimodalForwardPass& cache,
    const ws::math::Matrix<float>& output_delta);
[[nodiscard]] ws::core::Result<OptimizerState> make_optimizer_state(
    const Model::Impl& model, Optimizer optimizer);
[[nodiscard]] ws::core::Status apply_dense_gradients(
    Model::Impl& model, const DenseGradients& gradients,
    OptimizerState& optimizer, const TrainingOptions& options,
    std::uint64_t timestep);
[[nodiscard]] ws::core::Status apply_multimodal_gradients(
    Model::Impl& model, const MultimodalGradients& gradients,
    OptimizerState& optimizer, const TrainingOptions& options,
    std::uint64_t timestep);

[[nodiscard]] ws::core::Status write_model_payload(
    const Model::Impl& model, BinaryWriter& writer);
[[nodiscard]] ws::core::Result<std::unique_ptr<Model::Impl>> read_model_payload(
    BinaryReader& reader);

struct LoadedCheckpoint {
    std::unique_ptr<Model::Impl> model;
    TrainingOptions options;
    TrainingProgress progress;
    OptimizerState optimizer;
    std::mt19937_64 shuffle_rng;
    std::vector<std::size_t> order;
    bool order_valid = false;
    std::array<std::uint8_t, 32> fingerprint{};
};

[[nodiscard]] ws::core::Status write_checkpoint_file(
    const std::filesystem::path& path, const Model::Impl& model,
    const TrainingOptions& options, const TrainingProgress& progress,
    const OptimizerState& optimizer, const std::mt19937_64& shuffle_rng,
    const std::vector<std::size_t>& order, bool order_valid,
    const std::array<std::uint8_t, 32>& fingerprint);
[[nodiscard]] ws::core::Result<LoadedCheckpoint> read_checkpoint_file(
    const std::filesystem::path& path);

}  // namespace detail
}  // namespace ws::ai_gen
