#include <doctest/doctest.h>

#include "../src/model_impl.hpp"
#include "../src/sha256.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <sstream>
#include <string>
#include <vector>

namespace {

using namespace ws::ai_gen;
using Matrix = ws::math::Matrix<float>;
namespace fs = std::filesystem;

class TempDir {
public:
    TempDir() {
        static std::atomic<std::uint64_t> next{0};
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path_ = fs::temp_directory_path() /
                ("ws_ai_gen_multimodal_" + std::to_string(stamp) + "_" +
                 std::to_string(next.fetch_add(1)));
        fs::create_directories(path_);
    }
    ~TempDir() {
        std::error_code ignored;
        fs::remove_all(path_, ignored);
    }
    fs::path file(std::string_view name) const { return path_ / name; }
private:
    fs::path path_;
};

std::vector<std::uint8_t> read_bytes(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    REQUIRE(input.good());
    return std::vector<std::uint8_t>(std::istreambuf_iterator<char>(input),
                                     std::istreambuf_iterator<char>());
}

std::string hex_digest(const std::array<std::uint8_t, 32>& digest) {
    std::ostringstream out;
    out << std::hex << std::setfill('0');
    for (const std::uint8_t byte : digest) {
        out << std::setw(2) << static_cast<unsigned int>(byte);
    }
    return out.str();
}

TEST_CASE("SHA-256 standard vectors and streaming") {
    const std::string empty;
    CHECK(hex_digest(detail::sha256(std::span<const std::uint8_t>(
              reinterpret_cast<const std::uint8_t*>(empty.data()), empty.size()))) ==
          "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    const std::string abc = "abc";
    CHECK(hex_digest(detail::sha256(std::span<const std::uint8_t>(
              reinterpret_cast<const std::uint8_t*>(abc.data()), abc.size()))) ==
          "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    const std::string long_message =
        "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    detail::Sha256 streaming;
    streaming.update(std::span<const std::uint8_t>(
        reinterpret_cast<const std::uint8_t*>(long_message.data()), 7));
    streaming.update(std::span<const std::uint8_t>(
        reinterpret_cast<const std::uint8_t*>(long_message.data()) + 7,
        long_message.size() - 7));
    CHECK(hex_digest(streaming.finish()) ==
          "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
}

MultimodalSpec gradient_spec() {
    MultimodalSpec spec;
    spec.image = ImageEncoderSpec{
        {1, 2, 3},
        {Conv2DSpec{2, 1, 2, 1, 1, 0, 1, Activation::tanh}}};
    spec.text = TextEncoderSpec{4, 2, 2};
    spec.trunk = {{3, Activation::tanh}, {2, Activation::linear}};
    spec.output = ImageOutput{{1, 1, 2}};
    return spec;
}

MultimodalDataset gradient_data() {
    MultimodalDataset data;
    data.inputs.rows = 1;
    data.inputs.images = {0.2F, -0.4F, 0.7F, 0.1F, 0.3F, -0.2F};
    data.inputs.tokens = {2, 2};
    data.image_targets = {0.3F, -0.2F};
    return data;
}

void check_numeric_gradient(Model::Impl& model, const MultimodalDataset& data,
                            float& parameter, float analytic) {
    constexpr float epsilon = 1.0e-3F;
    const float original = parameter;
    parameter = original + epsilon;
    auto plus = model.dataset_loss(data);
    REQUIRE(plus.has_value());
    parameter = original - epsilon;
    auto minus = model.dataset_loss(data);
    REQUIRE(minus.has_value());
    parameter = original;
    const double numeric = (static_cast<double>(*plus) - *minus) / (2.0 * epsilon);
    CHECK(std::abs(numeric - analytic) <= 0.015 * (1.0 + std::abs(numeric)));
}

TEST_CASE("hybrid finite differences cover convolution embedding and trunk") {
    auto created = Model::Impl::create(gradient_spec(), 17);
    REQUIRE(created.has_value());
    auto& model = **created;
    const auto data = gradient_data();
    Model::Impl::MultimodalForwardPass cache;
    auto output = model.forward_multimodal(data.inputs, &cache);
    REQUIRE(output.has_value());
    Matrix delta(1, 2);
    for (std::size_t c = 0; c < 2; ++c) {
        delta(0, c) = (*output)(0, c) - data.image_targets[c];
    }
    auto gradients = detail::backward_multimodal(model, data.inputs, cache, delta);
    REQUIRE(gradients.has_value());

    for (std::size_t r = 0; r < model.conv_layers[0].weights.rows(); ++r) {
        for (std::size_t c = 0; c < model.conv_layers[0].weights.cols(); ++c) {
            check_numeric_gradient(model, data, model.conv_layers[0].weights(r, c),
                                   gradients->conv_weights[0](r, c));
        }
    }
    for (std::size_t c = 0; c < model.conv_layers[0].biases.size(); ++c) {
        check_numeric_gradient(model, data, model.conv_layers[0].biases[c],
                               gradients->conv_biases[0][c]);
    }
    for (std::size_t r = 0; r < model.embeddings.rows(); ++r) {
        for (std::size_t c = 0; c < model.embeddings.cols(); ++c) {
            check_numeric_gradient(model, data, model.embeddings(r, c),
                                   gradients->embeddings(r, c));
        }
    }
    for (std::size_t l = 0; l < model.layers.size(); ++l) {
        for (std::size_t r = 0; r < model.layers[l].weights.rows(); ++r) {
            for (std::size_t c = 0; c < model.layers[l].weights.cols(); ++c) {
                check_numeric_gradient(model, data, model.layers[l].weights(r, c),
                                       gradients->trunk.weights[l](r, c));
            }
        }
        for (std::size_t c = 0; c < model.layers[l].biases.size(); ++c) {
            check_numeric_gradient(model, data, model.layers[l].biases[c],
                                   gradients->trunk.biases[l][c]);
        }
    }
}

TEST_CASE("pooling forward and backward route channels and ties correctly") {
    for (const PoolKind kind : {PoolKind::max, PoolKind::average}) {
        MultimodalSpec spec;
        spec.image = ImageEncoderSpec{
            {2, 2, 2},
            {Conv2DSpec{2, 1, 1, 1, 1, 0, 0, Activation::linear},
             Pool2DSpec{kind, 2, 2, 0, 0}}};
        spec.trunk = {{2, Activation::linear}};
        spec.output = ImageOutput{{2, 1, 1}};
        auto created = Model::Impl::create(spec, 0);
        REQUIRE(created.has_value());
        auto& model = **created;
        model.conv_layers[0].weights(0, 0) = 1.0F;
        model.conv_layers[0].weights(0, 1) = 0.0F;
        model.conv_layers[0].weights(1, 0) = 0.0F;
        model.conv_layers[0].weights(1, 1) = 1.0F;
        std::fill(model.conv_layers[0].biases.begin(), model.conv_layers[0].biases.end(), 0.0F);
        model.layers[0].weights = Matrix::identity(2);
        std::fill(model.layers[0].biases.begin(), model.layers[0].biases.end(), 0.0F);
        MultimodalInputs inputs;
        inputs.rows = 1;
        inputs.images = {5.0F, 5.0F, 1.0F, 0.0F, 2.0F, 4.0F, 3.0F, 1.0F};
        Model::Impl::MultimodalForwardPass cache;
        auto output = model.forward_multimodal(inputs, &cache);
        REQUIRE(output.has_value());
        if (kind == PoolKind::max) {
            CHECK((*output)(0, 0) == 5.0F);
            CHECK((*output)(0, 1) == 4.0F);
        } else {
            CHECK((*output)(0, 0) == doctest::Approx(2.75F));
            CHECK((*output)(0, 1) == doctest::Approx(2.5F));
        }
        Matrix delta(1, 2);
        delta(0, 0) = 1.0F;
        delta(0, 1) = 1.0F;
        auto gradients = detail::backward_multimodal(model, inputs, cache, delta);
        REQUIRE(gradients.has_value());
        if (kind == PoolKind::max) {
            CHECK(cache.image_layers.back().pool_indices[0] == 0);
            CHECK(cache.image_layers.back().pool_indices[1] == 5);
        }
        CHECK(gradients->conv_weights[0](0, 0) ==
              doctest::Approx(kind == PoolKind::max ? 5.0F : 2.75F));
        CHECK(gradients->conv_weights[0](0, 1) ==
              doctest::Approx(kind == PoolKind::max ? 5.0F : 2.75F));
        CHECK(gradients->conv_weights[0](1, 0) ==
              doctest::Approx(kind == PoolKind::max ? 2.0F : 2.5F));
        CHECK(gradients->conv_weights[0](1, 1) ==
              doctest::Approx(kind == PoolKind::max ? 4.0F : 2.5F));
    }
}

MultimodalSpec hybrid_classifier_spec() {
    MultimodalSpec spec;
    spec.image = ImageEncoderSpec{
        {1, 2, 2},
        {Conv2DSpec{2, 2, 2, 1, 1, 0, 0, Activation::tanh}}};
    spec.text = TextEncoderSpec{6, 2, 3};
    spec.trunk = {{4, Activation::tanh}, {2, Activation::linear}};
    spec.output = ClassOutput{2};
    return spec;
}

MultimodalDataset hybrid_classifier_data() {
    MultimodalDataset data;
    data.inputs.rows = 4;
    data.inputs.images = {
        0.0F, 0.0F, 0.0F, 0.0F,
        1.0F, 1.0F, 1.0F, 1.0F,
        0.0F, 1.0F, 0.0F, 1.0F,
        1.0F, 0.0F, 1.0F, 0.0F};
    data.inputs.tokens = {0, 1, 2, 3, 0, 2, 1, 3};
    data.class_targets = {0, 1, 0, 1};
    return data;
}

TrainingOptions classifier_options() {
    TrainingOptions options;
    options.epochs = 3;
    options.batch_size = 3;
    options.learning_rate = 0.01F;
    options.optimizer = Optimizer::adam;
    options.seed = 44;
    return options;
}

TEST_CASE("hybrid v2 round trip and exact Adam resume") {
    TempDir temp;
    auto reference_model = Model::create(hybrid_classifier_spec(), 19);
    REQUIRE(reference_model.has_value());
    auto paused_model = Model::create(hybrid_classifier_spec(), 19);
    REQUIRE(paused_model.has_value());
    auto reference = TrainingSession::create(std::move(*reference_model),
                                             hybrid_classifier_data(), classifier_options());
    REQUIRE(reference.has_value());
    auto reference_report = reference->run(3);
    REQUIRE(reference_report.has_value());
    REQUIRE(reference->save_model(temp.file("reference.aigen")).has_value());
    REQUIRE(reference->save_checkpoint(temp.file("reference.aigenckpt")).has_value());

    auto paused = TrainingSession::create(std::move(*paused_model), hybrid_classifier_data(),
                                          classifier_options());
    REQUIRE(paused.has_value());
    RunOptions limit;
    limit.max_batches = 1;
    auto stopped = paused->run(3, limit);
    REQUIRE(stopped.has_value());
    CHECK(stopped->progress.next_batch == 1);
    REQUIRE(paused->save_checkpoint(temp.file("paused.aigenckpt")).has_value());
    auto resumed = TrainingSession::load_checkpoint(temp.file("paused.aigenckpt"),
                                                    hybrid_classifier_data());
    if (!resumed.has_value()) FAIL(resumed.error().message);
    REQUIRE(resumed.has_value());
    auto report = resumed->run(3);
    if (!report.has_value()) FAIL(report.error().message);
    REQUIRE(report.has_value());
    REQUIRE(resumed->save_model(temp.file("resumed.aigen")).has_value());
    REQUIRE(resumed->save_checkpoint(temp.file("resumed.aigenckpt")).has_value());
    CHECK(read_bytes(temp.file("reference.aigen")) ==
          read_bytes(temp.file("resumed.aigen")));
    CHECK(read_bytes(temp.file("reference.aigenckpt")) ==
          read_bytes(temp.file("resumed.aigenckpt")));

    auto loaded = Model::load(temp.file("reference.aigen"));
    REQUIRE(loaded.has_value());
    auto reference_predictions = reference->model()->get().predict_batch(
        hybrid_classifier_data().inputs);
    auto loaded_predictions = loaded->predict_batch(hybrid_classifier_data().inputs);
    REQUIRE(reference_predictions.has_value());
    REQUIRE(loaded_predictions.has_value());
    CHECK(*reference_predictions == *loaded_predictions);
    const auto bytes = read_bytes(temp.file("reference.aigen"));
    REQUIRE(bytes.size() > 12);
    CHECK(bytes[8] == 2);
    CHECK(bytes[9] == 0);
    CHECK(bytes[10] == 0);
    CHECK(bytes[11] == 0);
}

TEST_CASE("standalone image and text sessions resume exactly with both optimizers") {
    TempDir temp;
    for (const bool image_only : {true, false}) {
        for (const Optimizer optimizer : {Optimizer::sgd, Optimizer::adam}) {
            CAPTURE(image_only);
            CAPTURE(optimizer == Optimizer::adam);
            auto spec = hybrid_classifier_spec();
            auto data = hybrid_classifier_data();
            if (image_only) {
                spec.text.reset();
                data.inputs.tokens.clear();
            } else {
                spec.image.reset();
                data.inputs.images.clear();
            }
            auto options = classifier_options();
            options.optimizer = optimizer;
            const std::string suffix = std::string(image_only ? "image" : "text") +
                (optimizer == Optimizer::adam ? "-adam" : "-sgd");

            auto reference_model = Model::create(spec, 19);
            auto paused_model = Model::create(spec, 19);
            REQUIRE(reference_model.has_value());
            REQUIRE(paused_model.has_value());
            auto reference = TrainingSession::create(std::move(*reference_model), data, options);
            REQUIRE(reference.has_value());
            REQUIRE(reference->run(3).has_value());
            REQUIRE(reference->save_model(temp.file(suffix + "-reference.aigen")).has_value());
            REQUIRE(reference->save_checkpoint(
                temp.file(suffix + "-reference.aigenckpt")).has_value());

            auto paused = TrainingSession::create(std::move(*paused_model), data, options);
            REQUIRE(paused.has_value());
            RunOptions limit;
            limit.max_batches = 1;
            REQUIRE(paused->run(3, limit).has_value());
            REQUIRE(paused->save_checkpoint(temp.file(suffix + "-paused.aigenckpt")).has_value());
            auto resumed = TrainingSession::load_checkpoint(
                temp.file(suffix + "-paused.aigenckpt"), data);
            REQUIRE(resumed.has_value());
            REQUIRE(resumed->run(3).has_value());
            REQUIRE(resumed->save_model(temp.file(suffix + "-resumed.aigen")).has_value());
            REQUIRE(resumed->save_checkpoint(
                temp.file(suffix + "-resumed.aigenckpt")).has_value());
            CHECK(read_bytes(temp.file(suffix + "-reference.aigen")) ==
                  read_bytes(temp.file(suffix + "-resumed.aigen")));
            CHECK(read_bytes(temp.file(suffix + "-reference.aigenckpt")) ==
                  read_bytes(temp.file(suffix + "-resumed.aigenckpt")));
        }
    }
}

TEST_CASE("text classification probabilities IDs and loss reduction") {
    MultimodalSpec spec;
    spec.text = TextEncoderSpec{5, 3, 3};
    spec.trunk = {{4, Activation::tanh}, {2, Activation::linear}};
    spec.output = ClassOutput{2};
    auto model = Model::create(spec, 8);
    REQUIRE(model.has_value());
    MultimodalDataset data;
    data.inputs.rows = 4;
    data.inputs.tokens = {0, 0, 0, 1, 1, 1, 0, 1, 0, 1, 0, 1};
    data.class_targets = {0, 1, 0, 1};
    TrainingOptions options;
    options.epochs = 100;
    options.batch_size = 4;
    options.learning_rate = 0.03F;
    options.optimizer = Optimizer::adam;
    auto session = TrainingSession::create(std::move(*model), data, options);
    REQUIRE(session.has_value());
    auto report = session->run(100);
    REQUIRE(report.has_value());
    CHECK(report->final_loss < report->initial_loss);
    auto probabilities = session->model()->get().predict_batch(data.inputs);
    REQUIRE(probabilities.has_value());
    auto classes = session->model()->get().predict_classes(data.inputs);
    REQUIRE(classes.has_value());
    for (std::size_t r = 0; r < data.inputs.rows; ++r) {
        CHECK((*probabilities)[r * 2] + (*probabilities)[r * 2 + 1] ==
              doctest::Approx(1.0F));
        CHECK((*classes)[r] == static_cast<std::uint32_t>(
            (*probabilities)[r * 2 + 1] > (*probabilities)[r * 2]));
    }
    MultimodalInputs empty;
    auto empty_classes = session->model()->get().predict_classes(empty);
    REQUIRE(empty_classes.has_value());
    CHECK(empty_classes->empty());
}

TEST_CASE("multimodal input and target validation") {
    auto model = Model::create(hybrid_classifier_spec(), 0);
    REQUIRE(model.has_value());
    MultimodalInputs inputs = hybrid_classifier_data().inputs;
    inputs.images.pop_back();
    CHECK(!model->predict_batch(inputs).has_value());
    inputs = hybrid_classifier_data().inputs;
    inputs.tokens[0] = 6;
    CHECK(!model->predict_batch(inputs).has_value());
    MultimodalDataset data = hybrid_classifier_data();
    data.class_targets[0] = 2;
    CHECK(!TrainingSession::create(Model::create(hybrid_classifier_spec(), 0).value(),
                                   data, classifier_options()).has_value());
    MultimodalInputs no_images;
    no_images.rows = 1;
    no_images.tokens = {0, 1};
    CHECK(!model->predict_batch(no_images).has_value());
}

}  // namespace
