#include "model_impl.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>
#include <numeric>
#include <random>
#include <utility>

namespace ws::ai_gen {

using Matrix = ws::math::Matrix<float>;

struct TrainingSession::Impl {
    Impl(Model model_, TrainingData data_, TrainingOptions options_,
         TrainingProgress progress_, OptimizerState optimizer_,
         std::mt19937_64 shuffle_rng_, std::vector<std::size_t> order_,
         bool order_valid_, std::array<std::uint8_t, 32> fingerprint_)
        : model(std::move(model_)),
          data(std::move(data_)),
          options(options_),
          progress(progress_),
          optimizer(std::move(optimizer_)),
          shuffle_rng(shuffle_rng_),
          order(std::move(order_)),
          order_valid(order_valid_),
          fingerprint(fingerprint_) {}

    Model model;
    TrainingData data;
    TrainingOptions options;
    TrainingProgress progress;
    OptimizerState optimizer;
    std::mt19937_64 shuffle_rng;
    std::vector<std::size_t> order;
    bool order_valid = false;
    std::array<std::uint8_t, 32> fingerprint{};
    std::atomic<bool> stop_requested{false};
    std::atomic<bool> running{false};
    bool model_available = true;
};

namespace {

struct DataMetadata {
    std::size_t rows = 0;
    std::size_t batches_per_epoch = 0;
    LossKind loss_kind = LossKind::mse;
};

ws::core::Result<DataMetadata> validate_training_data(
    const Model::Impl& model, const TrainingData& data,
    const TrainingOptions& options) {
    WS_TRY(detail::validate_options(options));
    DataMetadata metadata;
    if (const auto* dense = std::get_if<NetworkSpec>(&model.spec)) {
        const auto* dataset = std::get_if<Dataset>(&data);
        if (dataset == nullptr) {
            return fail(AiGenError::dataset_mismatch,
                        "a dense model requires dense training data");
        }
        std::size_t parameters = 0;
        WS_TRY(detail::validate_spec(*dense, parameters));
        if (parameters != model.parameter_count ||
            model.output_size != dense->layers.back().units ||
            model.layers.size() != dense->layers.size() ||
            !model.conv_layers.empty() || model.embeddings.rows() != 0) {
            return fail(AiGenError::invalid_model,
                        "dense model storage does not match its architecture");
        }
        WS_TRY(detail::validate_data(*dataset, *dense));
        metadata.rows = dataset->rows;
    } else {
        const auto& spec = std::get<MultimodalSpec>(model.spec);
        const auto* dataset = std::get_if<MultimodalDataset>(&data);
        if (dataset == nullptr) {
            return fail(AiGenError::dataset_mismatch,
                        "a multimodal model requires multimodal training data");
        }
        std::size_t parameters = 0;
        std::size_t image_encoding = 0;
        std::size_t output_size = 0;
        WS_TRY(detail::validate_spec(spec, parameters, image_encoding, output_size));
        if (parameters != model.parameter_count ||
            image_encoding != model.image_encoding_size ||
            output_size != model.output_size) {
            return fail(AiGenError::invalid_model,
                        "multimodal model storage does not match its architecture");
        }
        WS_TRY(detail::validate_data(*dataset, spec, output_size));
        metadata.rows = dataset->inputs.rows;
        metadata.loss_kind = std::holds_alternative<ClassOutput>(spec.output)
                                 ? LossKind::cross_entropy
                                 : LossKind::mse;
    }
    metadata.batches_per_epoch = metadata.rows / options.batch_size +
                                 (metadata.rows % options.batch_size != 0 ? 1 : 0);
    return metadata;
}

ws::core::Result<float> training_loss(const Model::Impl& model,
                                      const TrainingData& data) {
    if (const auto* dataset = std::get_if<Dataset>(&data)) {
        return model.dataset_loss(*dataset);
    }
    return model.dataset_loss(std::get<MultimodalDataset>(data));
}

ws::core::Result<float> dense_batch(
    Model::Impl& model, const Dataset& dataset,
    std::span<const std::size_t> indices, OptimizerState& optimizer,
    const TrainingOptions& options, std::uint64_t timestep) {
    const std::size_t rows = indices.size();
    std::size_t input_count = 0;
    std::size_t target_count = 0;
    if (rows == 0 ||
        !detail::checked_multiply(rows, dataset.input_size, input_count) ||
        !detail::checked_multiply(rows, dataset.output_size, target_count)) {
        return fail(AiGenError::invalid_argument, "invalid dense mini-batch size");
    }
    std::vector<float> inputs(input_count);
    std::vector<float> targets(target_count);
    for (std::size_t r = 0; r < rows; ++r) {
        const std::size_t row = indices[r];
        if (row >= dataset.rows) {
            return fail(AiGenError::invalid_checkpoint,
                        "shuffle order exceeds the dataset");
        }
        std::copy_n(dataset.inputs.begin() +
                        static_cast<std::ptrdiff_t>(row * dataset.input_size),
                    dataset.input_size,
                    inputs.begin() + static_cast<std::ptrdiff_t>(r * dataset.input_size));
        std::copy_n(dataset.targets.begin() +
                        static_cast<std::ptrdiff_t>(row * dataset.output_size),
                    dataset.output_size,
                    targets.begin() + static_cast<std::ptrdiff_t>(r * dataset.output_size));
    }

    Model::Impl::ForwardPass cache;
    WS_TRY_ASSIGN(auto output, model.forward(inputs, rows, &cache));
    const auto& final_layer = model.layers.back();
    const float scale = 2.0F / static_cast<float>(target_count);
    Matrix delta(rows, dataset.output_size);
    double loss = 0.0;
    for (std::size_t r = 0; r < rows; ++r) {
        for (std::size_t c = 0; c < dataset.output_size; ++c) {
            const double error = static_cast<double>(output(r, c)) -
                                 targets[r * dataset.output_size + c];
            loss += error * error;
            delta(r, c) = scale * static_cast<float>(error) *
                          detail::activation_derivative(
                              final_layer.activation,
                              cache.preactivations.back()(r, c), output(r, c));
            if (!std::isfinite(delta(r, c)) || !std::isfinite(loss)) {
                return fail(AiGenError::numerical_failure,
                            "non-finite dense mini-batch loss or delta");
            }
        }
    }
    loss /= static_cast<double>(target_count);
    if (!std::isfinite(loss) || loss > std::numeric_limits<float>::max()) {
        return fail(AiGenError::numerical_failure, "dense mini-batch loss overflowed");
    }
    WS_TRY_ASSIGN(auto gradients,
                  detail::backward_dense(model.layers, cache, delta, false));
    WS_TRY(detail::apply_dense_gradients(model, gradients, optimizer, options, timestep));
    return static_cast<float>(loss);
}

ws::core::Result<float> multimodal_batch(
    Model::Impl& model, const MultimodalDataset& dataset,
    std::span<const std::size_t> indices, OptimizerState& optimizer,
    const TrainingOptions& options, std::uint64_t timestep) {
    const auto* spec = std::get_if<MultimodalSpec>(&model.spec);
    const std::size_t rows = indices.size();
    if (spec == nullptr || rows == 0) {
        return fail(AiGenError::invalid_argument, "invalid multimodal mini-batch");
    }
    MultimodalInputs batch;
    batch.rows = rows;
    std::size_t image_width = 0;
    if (spec->image) {
        if (!detail::image_volume(spec->image->input, image_width)) {
            return fail(AiGenError::invalid_model, "invalid image input shape");
        }
        batch.images.resize(rows * image_width);
    }
    const std::size_t token_width = spec->text ? spec->text->sequence_length : 0;
    batch.tokens.resize(rows * token_width);
    std::vector<std::uint32_t> class_targets;
    std::vector<float> image_targets;
    if (std::holds_alternative<ClassOutput>(spec->output)) {
        class_targets.resize(rows);
    } else {
        image_targets.resize(rows * model.output_size);
    }
    for (std::size_t r = 0; r < rows; ++r) {
        const std::size_t row = indices[r];
        if (row >= dataset.inputs.rows) {
            return fail(AiGenError::invalid_checkpoint,
                        "shuffle order exceeds the dataset");
        }
        for (std::size_t c = 0; c < image_width; ++c) {
            batch.images[r * image_width + c] =
                dataset.inputs.images[row * image_width + c];
        }
        for (std::size_t c = 0; c < token_width; ++c) {
            batch.tokens[r * token_width + c] =
                dataset.inputs.tokens[row * token_width + c];
        }
        if (!class_targets.empty()) {
            class_targets[r] = dataset.class_targets[row];
        } else {
            for (std::size_t c = 0; c < model.output_size; ++c) {
                image_targets[r * model.output_size + c] =
                    dataset.image_targets[row * model.output_size + c];
            }
        }
    }

    Model::Impl::MultimodalForwardPass cache;
    WS_TRY_ASSIGN(auto output, model.forward_multimodal(batch, &cache));
    Matrix delta(rows, model.output_size);
    double loss = 0.0;
    if (std::holds_alternative<ClassOutput>(spec->output)) {
        const Matrix& logits = cache.trunk.preactivations.back();
        const float scale = 1.0F / static_cast<float>(rows);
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
            loss += maximum + std::log(exponential_sum) -
                    logits(r, class_targets[r]);
            for (std::size_t c = 0; c < logits.cols(); ++c) {
                delta(r, c) = scale * output(r, c);
            }
            delta(r, class_targets[r]) -= scale;
        }
    } else {
        const float scale = 2.0F / static_cast<float>(rows * model.output_size);
        const auto& final_layer = model.layers.back();
        for (std::size_t r = 0; r < rows; ++r) {
            for (std::size_t c = 0; c < model.output_size; ++c) {
                const double error = static_cast<double>(output(r, c)) -
                                     image_targets[r * model.output_size + c];
                loss += error * error;
                delta(r, c) = scale * static_cast<float>(error) *
                              detail::activation_derivative(
                                  final_layer.activation,
                                  cache.trunk.preactivations.back()(r, c), output(r, c));
            }
        }
        loss /= static_cast<double>(rows * model.output_size);
    }
    if (!std::isfinite(loss) || loss > std::numeric_limits<float>::max()) {
        return fail(AiGenError::numerical_failure,
                    "multimodal mini-batch loss overflowed");
    }
    for (std::size_t r = 0; r < delta.rows(); ++r) {
        for (std::size_t c = 0; c < delta.cols(); ++c) {
            if (!std::isfinite(delta(r, c))) {
                return fail(AiGenError::numerical_failure,
                            "non-finite multimodal output delta");
            }
        }
    }
    WS_TRY_ASSIGN(auto gradients,
                  detail::backward_multimodal(model, batch, cache, delta));
    WS_TRY(detail::apply_multimodal_gradients(model, gradients, optimizer,
                                              options, timestep));
    return static_cast<float>(loss);
}

class RunGuard {
public:
    RunGuard(std::atomic<bool>& running, TrainingProgress& progress) noexcept
        : running_(running), progress_(progress) {}
    ~RunGuard() {
        if (progress_.status == TrainingStatus::running) {
            progress_.status = TrainingStatus::failed;
        }
        running_.store(false, std::memory_order_release);
    }

    RunGuard(const RunGuard&) = delete;
    RunGuard& operator=(const RunGuard&) = delete;

private:
    std::atomic<bool>& running_;
    TrainingProgress& progress_;
};

}  // namespace

TrainingSession::TrainingSession(std::unique_ptr<Impl> impl) noexcept
    : impl_(std::move(impl)) {}
TrainingSession::~TrainingSession() = default;
TrainingSession::TrainingSession(TrainingSession&&) noexcept = default;
TrainingSession& TrainingSession::operator=(TrainingSession&&) noexcept = default;

ws::core::Result<TrainingSession> TrainingSession::create(
    Model model, TrainingData data, TrainingOptions options) {
    return create_in_place(model, std::move(data), options);
}

ws::core::Result<TrainingSession> TrainingSession::create_in_place(
    Model& model, TrainingData data, TrainingOptions options) {
    try {
        if (!model.impl_) {
            return fail(AiGenError::invalid_argument, "model is moved from");
        }
        WS_TRY_ASSIGN(const auto metadata,
                      validate_training_data(*model.impl_, data, options));
        WS_TRY_ASSIGN(const auto fingerprint,
                      detail::data_fingerprint(data, model.impl_->spec));
        WS_TRY_ASSIGN(const float initial_loss, training_loss(*model.impl_, data));
        WS_TRY_ASSIGN(auto optimizer,
                      detail::make_optimizer_state(*model.impl_, options.optimizer));
        std::vector<std::size_t> order(metadata.rows);
        std::iota(order.begin(), order.end(), std::size_t{0});

        TrainingProgress progress;
        progress.status = TrainingStatus::ready;
        progress.loss_kind = metadata.loss_kind;
        progress.batches_per_epoch = metadata.batches_per_epoch;
        progress.last_loss = initial_loss;
        return TrainingSession(std::make_unique<Impl>(
            std::move(model), std::move(data), options, progress,
            std::move(optimizer), std::mt19937_64(options.seed), std::move(order),
            false, fingerprint));
    } catch (...) {
        return detail::current_exception("create training session");
    }
}

ws::core::Result<TrainingSession> TrainingSession::load_checkpoint(
    const std::filesystem::path& path, TrainingData data) {
    try {
        WS_TRY_ASSIGN(auto loaded, detail::read_checkpoint_file(path));
        Model model(std::move(loaded.model));
        WS_TRY_ASSIGN(const auto metadata,
                      validate_training_data(*model.impl_, data, loaded.options));
        const auto& progress = loaded.progress;
        if (progress.batches_per_epoch != metadata.batches_per_epoch ||
            progress.epoch != progress.completed_epochs ||
            progress.next_batch >= metadata.batches_per_epoch ||
            (!loaded.order_valid && progress.next_batch != 0) ||
            (progress.next_batch != 0 && !loaded.order_valid)) {
            return fail(AiGenError::invalid_checkpoint,
                        "checkpoint epoch/batch cursor is inconsistent");
        }
        std::size_t epoch_batches = 0;
        std::size_t expected_batches = 0;
        if (!detail::checked_multiply(progress.completed_epochs,
                                      metadata.batches_per_epoch, epoch_batches) ||
            !detail::checked_add(epoch_batches, progress.next_batch,
                                 expected_batches) ||
            expected_batches > std::numeric_limits<std::uint64_t>::max() ||
            progress.completed_batches != expected_batches ||
            progress.optimizer_step != expected_batches) {
            return fail(AiGenError::invalid_checkpoint,
                        "checkpoint cumulative counters do not match its cursor");
        }
        if (loaded.order.size() != metadata.rows) {
            return fail(AiGenError::invalid_checkpoint,
                        "checkpoint shuffle order has the wrong length");
        }
        WS_TRY_ASSIGN(const auto fingerprint,
                      detail::data_fingerprint(data, model.impl_->spec));
        if (fingerprint != loaded.fingerprint) {
            return fail(AiGenError::dataset_mismatch,
                        "checkpoint was created for different training data");
        }
        return TrainingSession(std::make_unique<Impl>(
            std::move(model), std::move(data), loaded.options, loaded.progress,
            std::move(loaded.optimizer), loaded.shuffle_rng,
            std::move(loaded.order), loaded.order_valid, loaded.fingerprint));
    } catch (...) {
        return detail::current_exception("load training checkpoint");
    }
}

ws::core::Result<CheckpointInfo> TrainingSession::inspect_checkpoint(
    const std::filesystem::path& path) {
    try {
        WS_TRY_ASSIGN(auto loaded, detail::read_checkpoint_file(path));
        CheckpointInfo info{loaded.model->spec, loaded.options, loaded.progress,
                            loaded.model->parameter_count, loaded.fingerprint};
        return info;
    } catch (...) {
        return detail::current_exception("inspect training checkpoint");
    }
}

ws::core::Result<TrainingReport> TrainingSession::run(
    std::size_t additional_epochs, RunOptions options) {
    try {
        if (!impl_ || !impl_->model_available || !impl_->model.impl_) {
            return fail(AiGenError::invalid_argument,
                        "training session has no available model");
        }
        if (additional_epochs == 0) {
            return fail(AiGenError::invalid_argument,
                        "additional epochs must be nonzero");
        }
        bool expected = false;
        if (!impl_->running.compare_exchange_strong(expected, true,
                                                    std::memory_order_acq_rel)) {
            return fail(AiGenError::training_running,
                        "training session is already running");
        }
        RunGuard guard(impl_->running, impl_->progress);
        impl_->progress.status = TrainingStatus::running;

        std::size_t target_epoch = 0;
        if (!detail::checked_add(impl_->progress.completed_epochs,
                                 additional_epochs, target_epoch)) {
            return fail(AiGenError::invalid_argument, "target epoch overflows size_t");
        }
        WS_TRY_ASSIGN(const float initial_loss,
                      training_loss(*impl_->model.impl_, impl_->data));
        const std::size_t rows = std::holds_alternative<Dataset>(impl_->data)
                                     ? std::get<Dataset>(impl_->data).rows
                                     : std::get<MultimodalDataset>(impl_->data).inputs.rows;
        std::size_t processed_batches = 0;
        while (impl_->progress.completed_epochs < target_epoch) {
            const bool predicate_stop = options.stop_requested && options.stop_requested();
            if (impl_->stop_requested.load(std::memory_order_acquire) || predicate_stop ||
                (options.max_batches != 0 && processed_batches >= options.max_batches)) {
                break;
            }
            if (impl_->progress.next_batch == 0 && !impl_->order_valid) {
                if (impl_->order.size() != rows) {
                    return fail(AiGenError::invalid_checkpoint,
                                "shuffle order length changed");
                }
                if (impl_->options.shuffle) {
                    std::shuffle(impl_->order.begin(), impl_->order.end(),
                                 impl_->shuffle_rng);
                }
                impl_->order_valid = true;
            }
            if (impl_->order.size() != rows ||
                impl_->progress.next_batch >= impl_->progress.batches_per_epoch ||
                impl_->progress.completed_batches ==
                    std::numeric_limits<std::uint64_t>::max()) {
                return fail(AiGenError::invalid_checkpoint,
                            "training cursor cannot start another batch");
            }
            std::size_t first = 0;
            if (!detail::checked_multiply(impl_->progress.next_batch,
                                          impl_->options.batch_size, first) ||
                first >= rows) {
                return fail(AiGenError::invalid_checkpoint,
                            "training mini-batch cursor is outside the dataset");
            }
            const std::size_t count = std::min(impl_->options.batch_size, rows - first);
            const std::span<const std::size_t> indices(
                impl_->order.data() + first, count);
            const std::uint64_t timestep = impl_->progress.optimizer_step + 1;
            float batch_loss = 0.0F;
            if (const auto* dataset = std::get_if<Dataset>(&impl_->data)) {
                WS_TRY_ASSIGN(batch_loss,
                              dense_batch(*impl_->model.impl_, *dataset, indices,
                                          impl_->optimizer, impl_->options, timestep));
            } else {
                WS_TRY_ASSIGN(batch_loss,
                              multimodal_batch(*impl_->model.impl_,
                                               std::get<MultimodalDataset>(impl_->data),
                                               indices, impl_->optimizer,
                                               impl_->options, timestep));
            }

            // The update and all counters become visible as one paused-state
            // transaction. Checkpoints are never written from inside this section.
            ++impl_->progress.completed_batches;
            impl_->progress.optimizer_step = impl_->progress.completed_batches;
            ++impl_->progress.next_batch;
            ++processed_batches;
            impl_->progress.last_loss = batch_loss;
            if (impl_->progress.next_batch == impl_->progress.batches_per_epoch) {
                impl_->progress.next_batch = 0;
                ++impl_->progress.epoch;
                ++impl_->progress.completed_epochs;
                impl_->order_valid = false;
            }
            if (options.on_progress) {
                options.on_progress(impl_->progress);
            }
        }

        WS_TRY_ASSIGN(const float final_loss,
                      training_loss(*impl_->model.impl_, impl_->data));
        impl_->progress.last_loss = final_loss;
        impl_->progress.status = impl_->progress.completed_epochs == target_epoch
                                     ? TrainingStatus::completed
                                     : TrainingStatus::stopped;
        return TrainingReport{initial_loss, final_loss, impl_->progress.loss_kind,
                              impl_->progress.status, impl_->progress};
    } catch (...) {
        return detail::current_exception("run training session");
    }
}

void TrainingSession::request_stop() noexcept {
    if (impl_) impl_->stop_requested.store(true, std::memory_order_release);
}

bool TrainingSession::stop_requested() const noexcept {
    return impl_ && impl_->stop_requested.load(std::memory_order_acquire);
}

void TrainingSession::reset_stop() noexcept {
    if (impl_ && !impl_->running.load(std::memory_order_acquire)) {
        impl_->stop_requested.store(false, std::memory_order_release);
    }
}

TrainingProgress TrainingSession::progress() const noexcept {
    return impl_ ? impl_->progress : TrainingProgress{};
}

ws::core::Result<std::reference_wrapper<const Model>> TrainingSession::model() const {
    try {
        if (!impl_ || !impl_->model_available || !impl_->model.impl_) {
            return fail(AiGenError::invalid_argument,
                        "training session has no available model");
        }
        if (impl_->running.load(std::memory_order_acquire)) {
            return fail(AiGenError::training_running,
                        "model access requires a paused training session");
        }
        return std::reference_wrapper<const Model>(impl_->model);
    } catch (...) {
        return detail::current_exception("inspect training model");
    }
}

ws::core::Result<Model> TrainingSession::take_model() {
    try {
        if (!impl_ || !impl_->model_available || !impl_->model.impl_) {
            return fail(AiGenError::invalid_argument,
                        "training session has no available model");
        }
        if (impl_->running.load(std::memory_order_acquire)) {
            return fail(AiGenError::training_running,
                        "cannot take a model while training is running");
        }
        impl_->model_available = false;
        return std::move(impl_->model);
    } catch (...) {
        return detail::current_exception("take training model");
    }
}

ws::core::Status TrainingSession::save_model(
    const std::filesystem::path& path) const {
    try {
        if (!impl_ || !impl_->model_available || !impl_->model.impl_) {
            return fail(AiGenError::invalid_argument,
                        "training session has no available model");
        }
        if (impl_->running.load(std::memory_order_acquire)) {
            return fail(AiGenError::training_running,
                        "cannot save a model while training is running");
        }
        return impl_->model.save(path);
    } catch (...) {
        return detail::current_exception("save training model");
    }
}

ws::core::Status TrainingSession::save_checkpoint(
    const std::filesystem::path& path) const {
    try {
        if (!impl_ || !impl_->model_available || !impl_->model.impl_) {
            return fail(AiGenError::invalid_argument,
                        "training session has no available model");
        }
        if (impl_->running.load(std::memory_order_acquire)) {
            return fail(AiGenError::training_running,
                        "cannot save a checkpoint while training is running");
        }
        return detail::write_checkpoint_file(
            path, *impl_->model.impl_, impl_->options, impl_->progress,
            impl_->optimizer, impl_->shuffle_rng, impl_->order,
            impl_->order_valid, impl_->fingerprint);
    } catch (...) {
        return detail::current_exception("save training checkpoint");
    }
}

ws::core::Result<TrainingReport> Model::train(
    const Dataset& dataset, const TrainingOptions& options) {
    try {
        WS_TRY_ASSIGN(auto session,
                      TrainingSession::create_in_place(*this, dataset, options));
        auto report = session.run(options.epochs);
        auto recovered = session.take_model();
        if (recovered) {
            *this = std::move(*recovered);
        }
        if (!report) {
            return ws::core::unexpected<ws::core::Error>(std::move(report.error()));
        }
        if (!recovered) {
            return ws::core::unexpected<ws::core::Error>(std::move(recovered.error()));
        }
        return std::move(*report);
    } catch (...) {
        return detail::current_exception("train model");
    }
}

}  // namespace ws::ai_gen
