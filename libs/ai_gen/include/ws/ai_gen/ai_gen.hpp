#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <variant>
#include <vector>

#include <ws/ai_gen/errors.hpp>

namespace ws::ai_gen {

// Serialized ids are fixed in model_file.cpp; do not reorder these values.
enum class Activation : std::uint32_t {
    linear = 0,
    relu = 1,
    sigmoid = 2,
    tanh = 3,
};

[[nodiscard]] std::string_view activation_name(Activation activation) noexcept;
[[nodiscard]] ws::core::Result<Activation> parse_activation(
    std::string_view name);

struct LayerSpec {
    std::size_t units = 0;
    Activation activation = Activation::linear;
};

struct NetworkSpec {
    std::size_t input_size = 0;
    std::vector<LayerSpec> layers;
};

struct ImageShape {
    std::size_t channels = 0;
    std::size_t height = 0;
    std::size_t width = 0;
};

struct Conv2DSpec {
    std::size_t output_channels = 0;
    std::size_t kernel_height = 0;
    std::size_t kernel_width = 0;
    std::size_t stride_height = 1;
    std::size_t stride_width = 1;
    std::size_t padding_height = 0;
    std::size_t padding_width = 0;
    Activation activation = Activation::relu;
};

enum class PoolKind : std::uint32_t {
    max = 0,
    average = 1,
};

struct Pool2DSpec {
    PoolKind kind = PoolKind::max;
    std::size_t kernel_height = 0;
    std::size_t kernel_width = 0;
    // Zero means the corresponding kernel dimension.
    std::size_t stride_height = 0;
    std::size_t stride_width = 0;
};

using ImageLayerSpec = std::variant<Conv2DSpec, Pool2DSpec>;

struct ImageEncoderSpec {
    ImageShape input;
    std::vector<ImageLayerSpec> layers;
};

struct TextEncoderSpec {
    std::size_t vocabulary_size = 0;
    std::size_t sequence_length = 0;
    std::size_t embedding_size = 0;
};

struct ClassOutput {
    std::size_t classes = 0;
};

struct ImageOutput {
    ImageShape shape;
};

using MultimodalOutput = std::variant<ClassOutput, ImageOutput>;

// At least one encoder is present. The image encoding is flattened, the text
// encoding is mean-pooled, and image-then-text feeds the shared dense trunk.
struct MultimodalSpec {
    std::optional<ImageEncoderSpec> image;
    std::optional<TextEncoderSpec> text;
    std::vector<LayerSpec> trunk;
    MultimodalOutput output;
};

using Architecture = std::variant<NetworkSpec, MultimodalSpec>;

// Flat row-major storage: input(row, column) is
// inputs[row * input_size + column], and likewise for targets.
struct Dataset {
    std::size_t rows = 0;
    std::size_t input_size = 0;
    std::size_t output_size = 0;
    std::vector<float> inputs;
    std::vector<float> targets;
};

// One owning batch. Image values are flat NCHW and tokens are row-major with
// the fixed sequence length in the model spec. Empty vectors mean an absent
// modality; rows == 0 is valid for prediction and requires empty storage.
struct MultimodalInputs {
    std::size_t rows = 0;
    std::vector<float> images;
    std::vector<std::uint32_t> tokens;
};

// Exactly one target vector is populated: class_targets for ClassOutput or
// flat NCHW image_targets for ImageOutput.
struct MultimodalDataset {
    MultimodalInputs inputs;
    std::vector<std::uint32_t> class_targets;
    std::vector<float> image_targets;
};

using TrainingData = std::variant<Dataset, MultimodalDataset>;

enum class Optimizer : std::uint32_t {
    sgd = 0,
    adam = 1,
};

struct TrainingOptions {
    std::size_t epochs = 100;
    std::size_t batch_size = 32;
    float learning_rate = 0.001F;
    Optimizer optimizer = Optimizer::adam;
    bool shuffle = true;
    // Initialization uses Model::create's seed; this independent seed drives
    // epoch shuffling only. Both are explicit so the streams cannot couple.
    std::uint64_t seed = 0;
    float adam_beta1 = 0.9F;
    float adam_beta2 = 0.999F;
    float adam_epsilon = 1.0e-8F;
};

enum class LossKind : std::uint32_t {
    mse = 0,
    cross_entropy = 1,
};

enum class TrainingStatus : std::uint32_t {
    ready = 0,
    running = 1,
    stopped = 2,
    completed = 3,
    failed = 4,
};

struct TrainingProgress {
    TrainingStatus status = TrainingStatus::ready;
    LossKind loss_kind = LossKind::mse;
    std::size_t epoch = 0;  // Zero-based current/next epoch.
    std::size_t next_batch = 0;
    std::size_t batches_per_epoch = 0;
    std::size_t completed_epochs = 0;
    std::uint64_t completed_batches = 0;
    std::uint64_t optimizer_step = 0;
    float last_loss = 0.0F;
};

struct TrainingReport {
    // Full-dataset loss immediately before and after this run. The first two
    // fields retain the dense v1 report's aggregate and naming compatibility.
    float initial_loss = 0.0F;
    float final_loss = 0.0F;
    LossKind loss_kind = LossKind::mse;
    TrainingStatus status = TrainingStatus::completed;
    TrainingProgress progress;
};

struct RunOptions {
    // Zero is unlimited. Reaching the limit is a successful stopped outcome.
    std::size_t max_batches = 0;
    // Polled only at mini-batch boundaries, in addition to request_stop().
    std::function<bool()> stop_requested;
    // Called on the training thread after each committed mini-batch.
    std::function<void(const TrainingProgress&)> on_progress;
};

// Defensive input bounds, not target model/checkpoint sizes.
inline constexpr std::uintmax_t max_model_file_size =
    256ULL * 1024ULL * 1024ULL;
inline constexpr std::uintmax_t max_checkpoint_file_size =
    1024ULL * 1024ULL * 1024ULL;

// Metadata-only checkpoint access for tools that must know the input layout
// before parsing a dataset. Loading the session still verifies the data hash.
struct CheckpointInfo {
    Architecture architecture;
    TrainingOptions options;
    TrainingProgress progress;
    std::size_t parameter_count = 0;
    std::array<std::uint8_t, 32> dataset_fingerprint{};
};

class TrainingSession;

class Model {
public:
    // Incomplete implementation storage; definitions remain under src/.
    struct Impl;

    // Glorot-uniform weights and zero biases. The local seeded RNG never
    // touches global random state.
    [[nodiscard]] static ws::core::Result<Model> create(
        const NetworkSpec& spec, std::uint64_t seed = 0);
    [[nodiscard]] static ws::core::Result<Model> create(
        const MultimodalSpec& spec, std::uint64_t seed = 0);
    [[nodiscard]] static ws::core::Result<Model> load(
        const std::filesystem::path& path);

    ~Model();
    Model(Model&&) noexcept;
    Model& operator=(Model&&) noexcept;
    Model(const Model&) = delete;
    Model& operator=(const Model&) = delete;

    [[nodiscard]] ws::core::Status save(
        const std::filesystem::path& path) const;

    [[nodiscard]] ws::core::Result<std::vector<float>> predict(
        std::span<const float> input) const;
    // Returns rows * output_size() values in row-major order. rows == 0 is a
    // valid empty batch and returns an empty vector.
    [[nodiscard]] ws::core::Result<std::vector<float>> predict_batch(
        std::span<const float> inputs, std::size_t rows) const;
    // Class models return probabilities; image models return flat NCHW.
    [[nodiscard]] ws::core::Result<std::vector<float>> predict_batch(
        const MultimodalInputs& inputs) const;
    [[nodiscard]] ws::core::Result<std::vector<std::uint32_t>> predict_classes(
        const MultimodalInputs& inputs) const;

    // Compatibility one-shot training: current weights are retained, while
    // optimizer and shuffle state start fresh. Use TrainingSession to resume
    // those states or to stop at a mini-batch boundary.
    [[nodiscard]] ws::core::Result<TrainingReport> train(
        const Dataset& dataset, const TrainingOptions& options);

    // Moved-from Models support destruction and move assignment only.
    // architecture() has a dense-NetworkSpec precondition; spec() supports all.
    [[nodiscard]] const NetworkSpec& architecture() const noexcept;
    [[nodiscard]] const Architecture& spec() const noexcept;
    [[nodiscard]] std::size_t output_size() const noexcept;
    [[nodiscard]] std::size_t parameter_count() const noexcept;

private:
    friend class TrainingSession;
    explicit Model(std::unique_ptr<Impl> impl) noexcept;
    std::unique_ptr<Impl> impl_;
};

// Owns a model, its training data, optimizer moments, and the exact shuffle
// cursor. Only request_stop/stop_requested are safe while another thread runs.
class TrainingSession {
public:
    [[nodiscard]] static ws::core::Result<TrainingSession> create(
        Model model, TrainingData data, TrainingOptions options);
    [[nodiscard]] static ws::core::Result<TrainingSession> load_checkpoint(
        const std::filesystem::path& path, TrainingData data);
    [[nodiscard]] static ws::core::Result<CheckpointInfo> inspect_checkpoint(
        const std::filesystem::path& path);

    ~TrainingSession();
    TrainingSession(TrainingSession&&) noexcept;
    TrainingSession& operator=(TrainingSession&&) noexcept;
    TrainingSession(const TrainingSession&) = delete;
    TrainingSession& operator=(const TrainingSession&) = delete;

    [[nodiscard]] ws::core::Result<TrainingReport> run(
        std::size_t additional_epochs, RunOptions options = {});
    void request_stop() noexcept;
    [[nodiscard]] bool stop_requested() const noexcept;
    void reset_stop() noexcept;

    // Progress/model access is paused-only. run/save reject a running session.
    [[nodiscard]] TrainingProgress progress() const noexcept;
    [[nodiscard]] ws::core::Result<std::reference_wrapper<const Model>> model() const;
    [[nodiscard]] ws::core::Result<Model> take_model();
    [[nodiscard]] ws::core::Status save_model(
        const std::filesystem::path& path) const;
    [[nodiscard]] ws::core::Status save_checkpoint(
        const std::filesystem::path& path) const;

private:
    friend class Model;
    [[nodiscard]] static ws::core::Result<TrainingSession> create_in_place(
        Model& model, TrainingData data, TrainingOptions options);
    struct Impl;
    explicit TrainingSession(std::unique_ptr<Impl> impl) noexcept;
    std::unique_ptr<Impl> impl_;
};

// Convenience for evaluating predictions made by Model::predict_batch.
[[nodiscard]] ws::core::Result<float> mean_squared_error(
    std::span<const float> predictions, std::span<const float> targets);

}  // namespace ws::ai_gen
