#include "binary.hpp"
#include "sha256.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <sstream>
#include <string>

namespace ws::ai_gen {
namespace {

using Matrix = ws::math::Matrix<float>;
using detail::BinaryReader;
using detail::BinaryWriter;
constexpr std::array<std::uint8_t, 8> kCheckpointMagic{
    'W', 'S', 'A', 'I', 'C', 'K', 'P', 'T',
};

bool valid_moment_matrix(const Matrix& moment, const Matrix& parameter) {
    return moment.rows() == parameter.rows() && moment.cols() == parameter.cols();
}

ws::core::Status write_matrix_values(BinaryWriter& writer, const Matrix& values,
                                     const Matrix& expected, bool nonnegative) {
    if (!valid_moment_matrix(values, expected)) {
        return fail(AiGenError::invalid_checkpoint, "optimizer moment shape mismatch");
    }
    for (std::size_t r = 0; r < values.rows(); ++r) {
        for (std::size_t c = 0; c < values.cols(); ++c) {
            if (!std::isfinite(values(r, c)) || (nonnegative && values(r, c) < 0.0F)) {
                return fail(AiGenError::numerical_failure,
                            "cannot save an invalid optimizer moment");
            }
            writer.write_float(values(r, c));
        }
    }
    return {};
}

ws::core::Status read_matrix_values(BinaryReader& reader, Matrix& values,
                                    const Matrix& expected, bool nonnegative) {
    if (!valid_moment_matrix(values, expected)) {
        return fail(AiGenError::invalid_checkpoint, "optimizer moment shape mismatch");
    }
    for (std::size_t r = 0; r < values.rows(); ++r) {
        for (std::size_t c = 0; c < values.cols(); ++c) {
            if (!reader.read_float(values(r, c)) || !std::isfinite(values(r, c)) ||
                (nonnegative && values(r, c) < 0.0F)) {
                return fail(AiGenError::invalid_checkpoint,
                            "truncated or invalid optimizer moments");
            }
        }
    }
    return {};
}

ws::core::Status write_vector_values(BinaryWriter& writer,
                                     const std::vector<float>& values,
                                     std::size_t expected, bool nonnegative) {
    if (values.size() != expected) {
        return fail(AiGenError::invalid_checkpoint, "optimizer bias moment mismatch");
    }
    for (const float value : values) {
        if (!std::isfinite(value) || (nonnegative && value < 0.0F)) {
            return fail(AiGenError::numerical_failure,
                        "cannot save an invalid optimizer bias moment");
        }
        writer.write_float(value);
    }
    return {};
}

ws::core::Status read_vector_values(BinaryReader& reader, std::vector<float>& values,
                                    std::size_t expected, bool nonnegative) {
    if (values.size() != expected) {
        return fail(AiGenError::invalid_checkpoint, "optimizer bias moment mismatch");
    }
    for (float& value : values) {
        if (!reader.read_float(value) || !std::isfinite(value) ||
            (nonnegative && value < 0.0F)) {
            return fail(AiGenError::invalid_checkpoint,
                        "truncated or invalid optimizer bias moments");
        }
    }
    return {};
}

template <typename Layers>
ws::core::Status write_moments(BinaryWriter& writer,
                               const std::vector<AdamLayer>& moments,
                               const Layers& layers) {
    if (moments.size() != layers.size()) {
        return fail(AiGenError::invalid_checkpoint, "optimizer layer count mismatch");
    }
    for (std::size_t i = 0; i < layers.size(); ++i) {
        WS_TRY(write_matrix_values(writer, moments[i].weight_first,
                                   layers[i].weights, false));
        WS_TRY(write_matrix_values(writer, moments[i].weight_second,
                                   layers[i].weights, true));
        WS_TRY(write_vector_values(writer, moments[i].bias_first,
                                   layers[i].biases.size(), false));
        WS_TRY(write_vector_values(writer, moments[i].bias_second,
                                   layers[i].biases.size(), true));
    }
    return {};
}

template <typename Layers>
ws::core::Status read_moments(BinaryReader& reader, std::vector<AdamLayer>& moments,
                              const Layers& layers) {
    if (moments.size() != layers.size()) {
        return fail(AiGenError::invalid_checkpoint, "optimizer layer count mismatch");
    }
    for (std::size_t i = 0; i < layers.size(); ++i) {
        WS_TRY(read_matrix_values(reader, moments[i].weight_first,
                                  layers[i].weights, false));
        WS_TRY(read_matrix_values(reader, moments[i].weight_second,
                                  layers[i].weights, true));
        WS_TRY(read_vector_values(reader, moments[i].bias_first,
                                  layers[i].biases.size(), false));
        WS_TRY(read_vector_values(reader, moments[i].bias_second,
                                  layers[i].biases.size(), true));
    }
    return {};
}

void write_progress(BinaryWriter& writer, const TrainingProgress& progress) {
    writer.write_u32(static_cast<std::uint32_t>(progress.status));
    writer.write_u32(static_cast<std::uint32_t>(progress.loss_kind));
    writer.write_size(progress.epoch);
    writer.write_size(progress.next_batch);
    writer.write_size(progress.batches_per_epoch);
    writer.write_size(progress.completed_epochs);
    writer.write_u64(progress.completed_batches);
    writer.write_u64(progress.optimizer_step);
    writer.write_float(progress.last_loss);
}

ws::core::Status read_progress(BinaryReader& reader, TrainingProgress& progress) {
    std::uint32_t status = 0;
    std::uint32_t loss = 0;
    if (!reader.read_u32(status) || !reader.read_u32(loss) ||
        !reader.read_size(progress.epoch) || !reader.read_size(progress.next_batch) ||
        !reader.read_size(progress.batches_per_epoch) ||
        !reader.read_size(progress.completed_epochs) ||
        !reader.read_u64(progress.completed_batches) ||
        !reader.read_u64(progress.optimizer_step) ||
        !reader.read_float(progress.last_loss) || status > 4 || loss > 1 ||
        status == static_cast<std::uint32_t>(TrainingStatus::running) ||
        status == static_cast<std::uint32_t>(TrainingStatus::failed) ||
        !std::isfinite(progress.last_loss)) {
        return fail(AiGenError::invalid_checkpoint, "invalid training progress record");
    }
    progress.status = static_cast<TrainingStatus>(status);
    progress.loss_kind = static_cast<LossKind>(loss);
    return {};
}

}  // namespace

namespace detail {

ws::core::Status write_checkpoint_file(
    const std::filesystem::path& path, const Model::Impl& model,
    const TrainingOptions& options, const TrainingProgress& progress,
    const OptimizerState& optimizer, const std::mt19937_64& shuffle_rng,
    const std::vector<std::size_t>& order, bool order_valid,
    const std::array<std::uint8_t, 32>& fingerprint) {
    if (path.empty()) {
        return fail(AiGenError::invalid_argument, "checkpoint output path is empty");
    }
    WS_TRY(validate_options(options));
    if (progress.status == TrainingStatus::running ||
        progress.status == TrainingStatus::failed || !std::isfinite(progress.last_loss)) {
        return fail(AiGenError::invalid_checkpoint, "cannot save this training state");
    }
    BinaryWriter payload;
    WS_TRY(write_model_payload(model, payload));
    payload.write_u32(static_cast<std::uint32_t>(options.optimizer));
    payload.write_u32(options.shuffle ? 1U : 0U);
    payload.write_size(options.epochs);
    payload.write_size(options.batch_size);
    payload.write_float(options.learning_rate);
    payload.write_u64(options.seed);
    payload.write_float(options.adam_beta1);
    payload.write_float(options.adam_beta2);
    payload.write_float(options.adam_epsilon);
    write_progress(payload, progress);
    if (options.optimizer == Optimizer::adam) {
        WS_TRY(write_moments(payload, optimizer.dense, model.layers));
        WS_TRY(write_moments(payload, optimizer.convolution, model.conv_layers));
        if (model.embeddings.rows() != 0) {
            WS_TRY(write_matrix_values(payload, optimizer.embedding_first,
                                       model.embeddings, false));
            WS_TRY(write_matrix_values(payload, optimizer.embedding_second,
                                       model.embeddings, true));
        }
    }
    std::ostringstream rng_stream;
    rng_stream << shuffle_rng;
    if (!rng_stream) {
        return fail(AiGenError::exception, "could not encode shuffle RNG state");
    }
    payload.write_string(rng_stream.str());
    payload.write_u32(order_valid ? 1U : 0U);
    // The previous order is needed at an epoch boundary too: the next epoch
    // shuffles that order rather than silently restarting from identity.
    payload.write_size(order.size());
    for (const std::size_t index : order) payload.write_size(index);
    payload.write_bytes(fingerprint);
    if (payload.bytes.size() > max_checkpoint_file_size - 52) {
        return fail(AiGenError::invalid_argument, "checkpoint exceeds its size limit");
    }
    const auto checksum = sha256(payload.bytes);
    BinaryWriter file;
    file.write_bytes(kCheckpointMagic);
    file.write_u32(1);
    file.write_u64(payload.bytes.size());
    file.write_bytes(payload.bytes);
    file.write_bytes(checksum);
    return atomic_write_file(path, file.bytes);
}

ws::core::Result<LoadedCheckpoint> read_checkpoint_file(
    const std::filesystem::path& path) {
    WS_TRY_ASSIGN(auto bytes,
                  read_binary_file(path, max_checkpoint_file_size, "checkpoint"));
    if (bytes.size() < 52 ||
        !std::equal(kCheckpointMagic.begin(), kCheckpointMagic.end(), bytes.begin())) {
        return fail(AiGenError::invalid_checkpoint, "checkpoint magic is not WSAICKPT");
    }
    BinaryReader file(bytes);
    file.position = kCheckpointMagic.size();
    std::uint32_t version = 0;
    std::uint64_t payload_size = 0;
    if (!file.read_u32(version) || !file.read_u64(payload_size)) {
        return fail(AiGenError::invalid_checkpoint, "truncated checkpoint header");
    }
    if (version != 1) {
        return fail(AiGenError::unsupported_version,
                    "checkpoint version " + std::to_string(version) + " is unsupported");
    }
    if (payload_size != bytes.size() - 52) {
        return fail(AiGenError::invalid_checkpoint, "checkpoint payload length mismatch");
    }
    const auto actual = sha256(std::span<const std::uint8_t>(
        bytes.data() + 20, static_cast<std::size_t>(payload_size)));
    std::array<std::uint8_t, 32> expected{};
    file.position = bytes.size() - expected.size();
    if (!file.read_bytes(expected) || actual != expected) {
        return fail(AiGenError::invalid_checkpoint, "checkpoint checksum mismatch");
    }

    BinaryReader reader(std::span<const std::uint8_t>(
        bytes.data() + 20, static_cast<std::size_t>(payload_size)));
    LoadedCheckpoint loaded;
    WS_TRY_ASSIGN(loaded.model, read_model_payload(reader));
    std::uint32_t optimizer = 0;
    std::uint32_t shuffle = 0;
    if (!reader.read_u32(optimizer) || !reader.read_u32(shuffle) || optimizer > 1 ||
        shuffle > 1 || !reader.read_size(loaded.options.epochs) ||
        !reader.read_size(loaded.options.batch_size) ||
        !reader.read_float(loaded.options.learning_rate) ||
        !reader.read_u64(loaded.options.seed) ||
        !reader.read_float(loaded.options.adam_beta1) ||
        !reader.read_float(loaded.options.adam_beta2) ||
        !reader.read_float(loaded.options.adam_epsilon)) {
        return fail(AiGenError::invalid_checkpoint, "invalid training options record");
    }
    loaded.options.optimizer = static_cast<Optimizer>(optimizer);
    loaded.options.shuffle = shuffle != 0;
    if (const auto status = validate_options(loaded.options); !status) {
        return fail(AiGenError::invalid_checkpoint,
                    "invalid checkpoint options: " + status.error().message);
    }
    WS_TRY(read_progress(reader, loaded.progress));
    WS_TRY_ASSIGN(loaded.optimizer,
                  make_optimizer_state(*loaded.model, loaded.options.optimizer));
    if (loaded.options.optimizer == Optimizer::adam) {
        WS_TRY(read_moments(reader, loaded.optimizer.dense, loaded.model->layers));
        WS_TRY(read_moments(reader, loaded.optimizer.convolution,
                            loaded.model->conv_layers));
        if (loaded.model->embeddings.rows() != 0) {
            WS_TRY(read_matrix_values(reader, loaded.optimizer.embedding_first,
                                      loaded.model->embeddings, false));
            WS_TRY(read_matrix_values(reader, loaded.optimizer.embedding_second,
                                      loaded.model->embeddings, true));
        }
    }
    std::string rng_state;
    if (!reader.read_string(rng_state, 16384)) {
        return fail(AiGenError::invalid_checkpoint, "invalid shuffle RNG record");
    }
    std::istringstream rng_stream(rng_state);
    rng_stream >> loaded.shuffle_rng;
    if (!rng_stream || rng_stream.peek() != std::char_traits<char>::eof()) {
        return fail(AiGenError::invalid_checkpoint, "malformed shuffle RNG state");
    }
    std::uint32_t order_valid = 0;
    if (!reader.read_u32(order_valid) || order_valid > 1) {
        return fail(AiGenError::invalid_checkpoint, "invalid shuffle-order flag");
    }
    loaded.order_valid = order_valid != 0;
    std::size_t count = 0;
    if (!reader.read_size(count) || count == 0 || count > reader.remaining() / 8) {
        return fail(AiGenError::invalid_checkpoint, "invalid shuffle-order length");
    }
    loaded.order.resize(count);
    std::vector<bool> seen(count, false);
    for (std::size_t& index : loaded.order) {
        if (!reader.read_size(index) || index >= count || seen[index]) {
            return fail(AiGenError::invalid_checkpoint,
                        "shuffle order is not a permutation");
        }
        seen[index] = true;
    }
    if (!reader.read_bytes(loaded.fingerprint) || reader.remaining() != 0) {
        return fail(AiGenError::invalid_checkpoint,
                    "truncated fingerprint or trailing checkpoint bytes");
    }
    const LossKind expected_loss =
        std::holds_alternative<MultimodalSpec>(loaded.model->spec) &&
                std::holds_alternative<ClassOutput>(
                    std::get<MultimodalSpec>(loaded.model->spec).output)
            ? LossKind::cross_entropy
            : LossKind::mse;
    if (loaded.progress.loss_kind != expected_loss ||
        loaded.progress.optimizer_step != loaded.progress.completed_batches) {
        return fail(AiGenError::invalid_checkpoint, "inconsistent checkpoint counters");
    }
    return loaded;
}

}  // namespace detail
}  // namespace ws::ai_gen
