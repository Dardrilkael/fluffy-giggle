#include "binary.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <string>

namespace ws::ai_gen {
namespace {

using detail::BinaryReader;
using detail::BinaryWriter;
constexpr std::array<std::uint8_t, 8> kMagic{
    'W', 'S', 'A', 'I', 'G', 'E', 'N', 0,
};

ws::core::Result<Activation> decode_v1_activation(std::uint32_t id) {
    switch (id) {
        case 0: return Activation::linear;
        case 1: return Activation::relu;
        case 2: return Activation::sigmoid;
        case 3: return Activation::tanh;
        default:
            return fail(AiGenError::invalid_model,
                        "unknown activation id " + std::to_string(id));
    }
}

bool v1_encoded_size(const NetworkSpec& spec, std::size_t& size) {
    size = 20;  // Magic, version, input width and layer count.
    std::size_t descriptors = 0;
    if (!detail::checked_multiply(spec.layers.size(), 8, descriptors) ||
        !detail::checked_add(size, descriptors, size)) {
        return false;
    }
    std::size_t previous = spec.input_size;
    for (const LayerSpec& layer : spec.layers) {
        std::size_t weights = 0;
        std::size_t values = 0;
        std::size_t payload = 0;
        if (!detail::checked_add(size, 16, size) ||
            !detail::checked_multiply(previous, layer.units, weights) ||
            !detail::checked_add(weights, layer.units, values) ||
            !detail::checked_multiply(values, sizeof(float), payload) ||
            !detail::checked_add(size, payload, size)) {
            return false;
        }
        previous = layer.units;
    }
    return true;
}

ws::core::Status save_v1(const Model::Impl& model, const NetworkSpec& spec,
                         const std::filesystem::path& path) {
    std::size_t parameters = 0;
    WS_TRY(detail::validate_spec(spec, parameters));
    if (parameters != model.parameter_count ||
        model.layers.size() != spec.layers.size()) {
        return fail(AiGenError::invalid_model, "model architecture/storage mismatch");
    }
    std::size_t expected_size = 0;
    if (!v1_encoded_size(spec, expected_size) || expected_size > max_model_file_size) {
        return fail(AiGenError::invalid_argument, "model exceeds the WSAIGEN size limit");
    }
    BinaryWriter writer;
    writer.write_bytes(kMagic);
    writer.write_u32(1);
    writer.write_u32(static_cast<std::uint32_t>(spec.input_size));
    writer.write_u32(static_cast<std::uint32_t>(spec.layers.size()));
    for (const LayerSpec& layer : spec.layers) {
        writer.write_u32(static_cast<std::uint32_t>(layer.units));
        writer.write_u32(static_cast<std::uint32_t>(layer.activation));
    }
    for (std::size_t l = 0; l < model.layers.size(); ++l) {
        const auto& layer = model.layers[l];
        const std::size_t previous = l == 0 ? spec.input_size : spec.layers[l - 1].units;
        if (layer.weights.rows() != previous || layer.weights.cols() != spec.layers[l].units ||
            layer.biases.size() != spec.layers[l].units || layer.activation != spec.layers[l].activation) {
            return fail(AiGenError::invalid_model, "dense tensor/descriptor mismatch");
        }
        writer.write_u64(layer.weights.rows() * layer.weights.cols());
        writer.write_u64(layer.biases.size());
        for (std::size_t r = 0; r < layer.weights.rows(); ++r) {
            for (std::size_t c = 0; c < layer.weights.cols(); ++c) {
                if (!std::isfinite(layer.weights(r, c))) {
                    return fail(AiGenError::numerical_failure, "cannot save non-finite weight");
                }
                writer.write_float(layer.weights(r, c));
            }
        }
        for (const float bias : layer.biases) {
            if (!std::isfinite(bias)) {
                return fail(AiGenError::numerical_failure, "cannot save non-finite bias");
            }
            writer.write_float(bias);
        }
    }
    if (writer.bytes.size() != expected_size) {
        return fail(AiGenError::exception, "internal v1 encoding size mismatch");
    }
    return detail::atomic_write_file(path, writer.bytes);
}

ws::core::Result<std::unique_ptr<Model::Impl>> load_v1(BinaryReader& reader,
                                                       std::size_t file_size) {
    NetworkSpec spec;
    std::uint32_t input_size = 0;
    std::uint32_t layer_count = 0;
    if (!reader.read_u32(input_size) || !reader.read_u32(layer_count) ||
        input_size == 0 || layer_count == 0 || layer_count > reader.remaining() / 8) {
        return fail(AiGenError::invalid_model, "invalid v1 architecture counts");
    }
    spec.input_size = input_size;
    spec.layers.reserve(layer_count);
    for (std::uint32_t i = 0; i < layer_count; ++i) {
        std::uint32_t units = 0;
        std::uint32_t activation = 0;
        if (!reader.read_u32(units) || !reader.read_u32(activation) || units == 0) {
            return fail(AiGenError::invalid_model, "truncated v1 layer descriptor");
        }
        WS_TRY_ASSIGN(auto decoded, decode_v1_activation(activation));
        spec.layers.push_back(LayerSpec{units, decoded});
    }
    std::size_t parameters = 0;
    if (const auto status = detail::validate_spec(spec, parameters); !status) {
        return fail(AiGenError::invalid_model,
                    "invalid saved architecture: " + status.error().message);
    }
    std::size_t expected_size = 0;
    if (!v1_encoded_size(spec, expected_size) || expected_size != file_size) {
        return fail(AiGenError::invalid_model,
                    "v1 payload length does not match its architecture");
    }
    WS_TRY_ASSIGN(auto model, Model::Impl::create(spec, 0));
    for (auto& layer : model->layers) {
        std::uint64_t weights = 0;
        std::uint64_t biases = 0;
        if (!reader.read_u64(weights) || !reader.read_u64(biases) ||
            weights != layer.weights.rows() * layer.weights.cols() ||
            biases != layer.biases.size()) {
            return fail(AiGenError::invalid_model, "invalid v1 tensor counts");
        }
        for (std::size_t r = 0; r < layer.weights.rows(); ++r) {
            for (std::size_t c = 0; c < layer.weights.cols(); ++c) {
                if (!reader.read_float(layer.weights(r, c)) ||
                    !std::isfinite(layer.weights(r, c))) {
                    return fail(AiGenError::invalid_model,
                                "truncated or non-finite v1 weights");
                }
            }
        }
        for (float& bias : layer.biases) {
            if (!reader.read_float(bias) || !std::isfinite(bias)) {
                return fail(AiGenError::invalid_model,
                            "truncated or non-finite v1 biases");
            }
        }
    }
    if (reader.remaining() != 0) {
        return fail(AiGenError::invalid_model, "unexpected trailing v1 bytes");
    }
    return model;
}

}  // namespace

ws::core::Status Model::Impl::save(const std::filesystem::path& path) const {
    if (path.empty()) {
        return fail(AiGenError::invalid_argument, "model output path is empty");
    }
    if (const auto* dense = std::get_if<NetworkSpec>(&spec)) {
        return save_v1(*this, *dense, path);
    }
    BinaryWriter writer;
    writer.write_bytes(kMagic);
    writer.write_u32(2);
    WS_TRY(detail::write_model_payload(*this, writer));
    if (writer.bytes.size() > max_model_file_size) {
        return fail(AiGenError::invalid_argument, "model exceeds the WSAIGEN size limit");
    }
    return detail::atomic_write_file(path, writer.bytes);
}

ws::core::Result<std::unique_ptr<Model::Impl>> Model::Impl::load(
    const std::filesystem::path& path) {
    WS_TRY_ASSIGN(auto bytes,
                  detail::read_binary_file(path, max_model_file_size, "model"));
    if (bytes.size() < 12 || !std::equal(kMagic.begin(), kMagic.end(), bytes.begin())) {
        return fail(AiGenError::invalid_model, "model magic is not WSAIGEN");
    }
    BinaryReader reader(bytes);
    reader.position = kMagic.size();
    std::uint32_t version = 0;
    if (!reader.read_u32(version)) {
        return fail(AiGenError::invalid_model, "truncated model version");
    }
    if (version == 1) return load_v1(reader, bytes.size());
    if (version != 2) {
        return fail(AiGenError::unsupported_version,
                    "WSAIGEN version " + std::to_string(version) + " is not supported");
    }
    WS_TRY_ASSIGN(auto model, detail::read_model_payload(reader));
    if (reader.remaining() != 0) {
        return fail(AiGenError::invalid_model, "unexpected trailing v2 model bytes");
    }
    return model;
}

ws::core::Result<Model> Model::load(const std::filesystem::path& path) {
    try {
        WS_TRY_ASSIGN(auto impl, Impl::load(path));
        return Model(std::move(impl));
    } catch (...) {
        return detail::current_exception("load model");
    }
}

ws::core::Status Model::save(const std::filesystem::path& path) const {
    try {
        if (!impl_) {
            return fail(AiGenError::invalid_argument, "model is moved from");
        }
        return impl_->save(path);
    } catch (...) {
        return detail::current_exception("save model");
    }
}

}  // namespace ws::ai_gen
