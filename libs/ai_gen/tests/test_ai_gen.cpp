#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <ws/ai_gen/ai_gen.hpp>
#include <ws/ai_gen/errors.hpp>

#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace {

using ws::ai_gen::Activation;
using ws::ai_gen::AiGenError;
using ws::ai_gen::Dataset;
using ws::ai_gen::LayerSpec;
using ws::ai_gen::Model;
using ws::ai_gen::NetworkSpec;
using ws::ai_gen::Optimizer;
using ws::ai_gen::TrainingOptions;

namespace fs = std::filesystem;

class TempDir {
public:
    TempDir() {
        static std::atomic<std::uint64_t> next{0};
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path_ = fs::temp_directory_path() /
                ("ws_ai_gen_" + std::to_string(stamp) + "_" +
                 std::to_string(next.fetch_add(1)));
        fs::create_directories(path_);
    }
    ~TempDir() {
        std::error_code ignored;
        fs::remove_all(path_, ignored);
    }
    [[nodiscard]] fs::path file(std::string_view name) const { return path_ / name; }

private:
    fs::path path_;
};

struct FixtureLayer {
    std::uint32_t units = 0;
    Activation activation = Activation::linear;
    std::vector<float> weights;
    std::vector<float> biases;
};

void put_u32(std::vector<std::uint8_t>& bytes, std::uint32_t value) {
    for (unsigned int i = 0; i < 4; ++i) {
        bytes.push_back(static_cast<std::uint8_t>(value >> (i * 8U)));
    }
}

void put_u64(std::vector<std::uint8_t>& bytes, std::uint64_t value) {
    for (unsigned int i = 0; i < 8; ++i) {
        bytes.push_back(static_cast<std::uint8_t>(value >> (i * 8U)));
    }
}

void put_float(std::vector<std::uint8_t>& bytes, float value) {
    put_u32(bytes, std::bit_cast<std::uint32_t>(value));
}

void write_bytes(const fs::path& path, const std::vector<std::uint8_t>& bytes) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    REQUIRE(out.good());
    out.write(reinterpret_cast<const char*>(bytes.data()),
              static_cast<std::streamsize>(bytes.size()));
    REQUIRE(out.good());
}

std::vector<std::uint8_t> read_bytes(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    REQUIRE(in.good());
    return std::vector<std::uint8_t>(std::istreambuf_iterator<char>(in),
                                     std::istreambuf_iterator<char>());
}

std::vector<std::uint8_t> fixture_bytes(
    std::uint32_t inputs, const std::vector<FixtureLayer>& layers) {
    std::vector<std::uint8_t> bytes{'W', 'S', 'A', 'I', 'G', 'E', 'N', 0};
    put_u32(bytes, 1);
    put_u32(bytes, inputs);
    put_u32(bytes, static_cast<std::uint32_t>(layers.size()));
    for (const auto& layer : layers) {
        put_u32(bytes, layer.units);
        put_u32(bytes, static_cast<std::uint32_t>(layer.activation));
    }
    for (const auto& layer : layers) {
        put_u64(bytes, layer.weights.size());
        put_u64(bytes, layer.biases.size());
        for (const float value : layer.weights) put_float(bytes, value);
        for (const float value : layer.biases) put_float(bytes, value);
    }
    return bytes;
}

Model load_fixture(std::uint32_t inputs, const std::vector<FixtureLayer>& layers,
                   const fs::path& path) {
    write_bytes(path, fixture_bytes(inputs, layers));
    auto loaded = Model::load(path);
    REQUIRE(loaded.has_value());
    return std::move(*loaded);
}

Model create_model(const NetworkSpec& spec, std::uint64_t seed = 0) {
    auto created = Model::create(spec, seed);
    REQUIRE(created.has_value());
    return std::move(*created);
}

std::vector<float> predict(const Model& model, const std::vector<float>& input) {
    auto output = model.predict(input);
    REQUIRE(output.has_value());
    return std::move(*output);
}

void check_error(const ws::core::Error& error, AiGenError code) {
    CHECK(error.code == static_cast<std::int32_t>(code));
    CHECK(error.category == std::string_view{"ai_gen"});
    CHECK(!error.message.empty());
}

TEST_CASE("activation names, errors and architecture validation") {
    using ws::ai_gen::activation_name;
    using ws::ai_gen::parse_activation;
    for (const Activation activation : {Activation::linear, Activation::relu,
                                        Activation::sigmoid, Activation::tanh}) {
        auto parsed = parse_activation(activation_name(activation));
        REQUIRE(parsed.has_value());
        CHECK(*parsed == activation);
    }
    auto upper = parse_activation("ReLU");
    REQUIRE(upper.has_value());
    CHECK(*upper == Activation::relu);
    auto bad_name = parse_activation("softmax");
    REQUIRE(!bad_name.has_value());
    check_error(bad_name.error(), AiGenError::invalid_argument);

    CHECK(Model::create(NetworkSpec{}).error().code ==
          static_cast<std::int32_t>(AiGenError::invalid_argument));
    CHECK(Model::create(NetworkSpec{1, {}}).error().code ==
          static_cast<std::int32_t>(AiGenError::invalid_argument));
    CHECK(Model::create(NetworkSpec{1, {{0, Activation::relu}}}).error().code ==
          static_cast<std::int32_t>(AiGenError::invalid_argument));
    CHECK(Model::create(NetworkSpec{
              1, {{1, static_cast<Activation>(99)}}}).error().code ==
          static_cast<std::int32_t>(AiGenError::invalid_argument));

    const auto error = ws::ai_gen::make_ai_gen_error(
        AiGenError::invalid_model, "bad model");
    CHECK(error.category == std::string_view{"ai_gen"});
    CHECK(error.message == "bad model");
    CHECK(!ws::ai_gen::describe(static_cast<AiGenError>(999)).empty());
}

TEST_CASE("seeded creation is repeatable and reports parameter counts") {
    const NetworkSpec spec{3, {{4, Activation::relu}, {2, Activation::linear}}};
    Model first = create_model(spec, 1234);
    Model same = create_model(spec, 1234);
    Model different = create_model(spec, 1235);
    CHECK(first.parameter_count() == 3 * 4 + 4 + 4 * 2 + 2);
    CHECK(first.output_size() == 2);
    REQUIRE(first.architecture().layers.size() == 2);
    CHECK(first.architecture().layers[0].activation == Activation::relu);
    const std::vector<float> input{0.25F, -1.0F, 2.0F};
    CHECK(predict(first, input) == predict(same, input));
    CHECK(predict(first, input) != predict(different, input));
}

TEST_CASE("known weights produce exact forward shapes and values") {
    TempDir temp;
    Model model = load_fixture(
        2,
        {{2, Activation::linear, {1.0F, 2.0F, -1.0F, 0.5F}, {0.5F, -0.5F}},
         {1, Activation::tanh, {2.0F, -1.0F}, {0.25F}}},
        temp.file("forward.aigen"));
    const auto one = predict(model, {1.0F, 2.0F});
    REQUIRE(one.size() == 1);
    CHECK(one[0] == doctest::Approx(std::tanh(-3.25F)).epsilon(1e-6));

    auto batch = model.predict_batch(
        std::array<float, 4>{1.0F, 2.0F, 0.0F, 0.0F}, 2);
    REQUIRE(batch.has_value());
    REQUIRE(batch->size() == 2);
    CHECK((*batch)[0] == doctest::Approx(one[0]));
    CHECK((*batch)[1] == doctest::Approx(std::tanh(1.75F)).epsilon(1e-6));
    auto empty = model.predict_batch({}, 0);
    REQUIRE(empty.has_value());
    CHECK(empty->empty());
    CHECK(!model.predict_batch(std::array<float, 1>{1.0F}, 0).has_value());
    CHECK(!model.predict_batch(std::array<float, 3>{1.0F, 2.0F, 3.0F}, 2)
               .has_value());
}

TEST_CASE("activation evaluation covers ReLU zero and stable sigmoid extremes") {
    TempDir temp;
    Model sigmoid = load_fixture(
        1, {{1, Activation::sigmoid, {1.0F}, {0.0F}}},
        temp.file("sigmoid.aigen"));
    CHECK(predict(sigmoid, {-1000.0F})[0] == 0.0F);
    CHECK(predict(sigmoid, {1000.0F})[0] == 1.0F);
    CHECK(predict(sigmoid, {0.0F})[0] == 0.5F);

    Model relu = load_fixture(1, {{1, Activation::relu, {1.0F}, {0.0F}}},
                              temp.file("relu.aigen"));
    CHECK(predict(relu, {-3.0F})[0] == 0.0F);
    CHECK(predict(relu, {0.0F})[0] == 0.0F);
    CHECK(predict(relu, {3.0F})[0] == 3.0F);
}

TEST_CASE("MSE averages every output element and rejects bad spans") {
    const std::array<float, 4> predictions{1.0F, 3.0F, -1.0F, 5.0F};
    const std::array<float, 4> targets{0.0F, 1.0F, 1.0F, 1.0F};
    auto mse = ws::ai_gen::mean_squared_error(predictions, targets);
    REQUIRE(mse.has_value());
    CHECK(*mse == doctest::Approx(6.25F));
    CHECK(!ws::ai_gen::mean_squared_error({}, {}).has_value());
    CHECK(!ws::ai_gen::mean_squared_error(predictions,
                                          std::span<const float>(targets).first(2))
               .has_value());
    const std::array<float, 1> nan{std::numeric_limits<float>::quiet_NaN()};
    CHECK(!ws::ai_gen::mean_squared_error(nan, nan).has_value());
}

TEST_CASE("one SGD step matches the hand-derived MSE gradient") {
    TempDir temp;
    Model model = load_fixture(
        1, {{1, Activation::linear, {0.5F}, {-0.25F}}},
        temp.file("sgd.aigen"));
    const Dataset data{2, 1, 1, {1.0F, 3.0F}, {2.0F, 4.0F}};
    TrainingOptions options;
    options.epochs = 1;
    options.batch_size = 2;
    options.learning_rate = 0.1F;
    options.optimizer = Optimizer::sgd;
    options.shuffle = false;
    auto report = model.train(data, options);
    REQUIRE(report.has_value());
    CHECK(report->initial_loss == doctest::Approx(5.3125F));
    CHECK(report->final_loss == doctest::Approx(0.29F).epsilon(1e-6));
    CHECK(predict(model, {0.0F})[0] == doctest::Approx(0.2F).epsilon(1e-6));
    CHECK(predict(model, {1.0F})[0] == doctest::Approx(1.7F).epsilon(1e-6));
}

TEST_CASE("short final batches and multiple outputs normalize once") {
    TempDir temp;
    Model model = load_fixture(
        1, {{2, Activation::linear, {0.0F, 0.0F}, {0.0F, 0.0F}}},
        temp.file("partial.aigen"));
    const Dataset data{3, 1, 2,
                       {1.0F, 1.0F, 1.0F},
                       {2.0F, 4.0F, 6.0F, 8.0F, 10.0F, 12.0F}};
    TrainingOptions options;
    options.epochs = 1;
    options.batch_size = 2;
    options.learning_rate = 0.1F;
    options.optimizer = Optimizer::sgd;
    options.shuffle = false;
    auto report = model.train(data, options);
    REQUIRE(report.has_value());
    CHECK(report->initial_loss == doctest::Approx(364.0 / 6.0).epsilon(1e-6));
    CHECK(report->final_loss == doctest::Approx(162.4576 / 6.0).epsilon(1e-6));
    const auto bias = predict(model, {0.0F});
    const auto output = predict(model, {1.0F});
    CHECK(bias[0] == doctest::Approx(1.32F).epsilon(1e-6));
    CHECK(bias[1] == doctest::Approx(1.68F).epsilon(1e-6));
    CHECK(output[0] == doctest::Approx(2.64F).epsilon(1e-6));
    CHECK(output[1] == doctest::Approx(3.36F).epsilon(1e-6));
}

TEST_CASE("Adam advances one timestep per batch across every layer") {
    TempDir temp;
    Model model = load_fixture(
        1,
        {{1, Activation::linear, {0.5F}, {0.0F}},
         {1, Activation::linear, {0.25F}, {0.0F}}},
        temp.file("adam.aigen"));
    const Dataset data{1, 1, 1, {1.0F}, {1.0F}};
    TrainingOptions options;
    options.epochs = 1;
    options.batch_size = 1;
    options.learning_rate = 0.01F;
    options.optimizer = Optimizer::adam;
    options.shuffle = false;
    auto report = model.train(data, options);
    REQUIRE(report.has_value());
    CHECK(report->initial_loss == doctest::Approx(0.765625F));
    CHECK(report->final_loss == doctest::Approx(0.73068304F).epsilon(1e-6));
    CHECK(predict(model, {0.0F})[0] == doctest::Approx(0.0126F).epsilon(1e-6));
    CHECK(predict(model, {1.0F})[0] == doctest::Approx(0.1452F).epsilon(1e-6));
}

TEST_CASE("training validates data and options before changing weights") {
    Model model = create_model({2, {{1, Activation::linear}}});
    const Dataset valid{2, 2, 1, {0.0F, 0.0F, 1.0F, 1.0F}, {0.0F, 2.0F}};
    TrainingOptions options;
    options.optimizer = Optimizer::sgd;
    options.shuffle = false;
    options.epochs = 0;
    CHECK(!model.train(valid, options).has_value());
    options.epochs = 1;
    options.batch_size = 0;
    CHECK(!model.train(valid, options).has_value());
    options.batch_size = 1;
    options.learning_rate = std::numeric_limits<float>::infinity();
    CHECK(!model.train(valid, options).has_value());
    options.learning_rate = 0.1F;
    options.adam_beta1 = 1.0F;
    CHECK(!model.train(valid, options).has_value());
    options.adam_beta1 = 0.9F;
    options.optimizer = static_cast<Optimizer>(99);
    CHECK(!model.train(valid, options).has_value());
    options.optimizer = Optimizer::sgd;

    Dataset bad = valid;
    bad.rows = 0;
    CHECK(!model.train(bad, options).has_value());
    bad = valid;
    bad.inputs.pop_back();
    CHECK(!model.train(bad, options).has_value());
    bad = valid;
    bad.input_size = 1;
    CHECK(!model.train(bad, options).has_value());
    bad = valid;
    bad.targets[0] = std::numeric_limits<float>::quiet_NaN();
    CHECK(!model.train(bad, options).has_value());
    const std::array<float, 2> nonfinite_input{
        std::numeric_limits<float>::infinity(), 0.0F};
    CHECK(!model.predict(nonfinite_input).has_value());
}

TEST_CASE("identical seeds repeat training and shuffling") {
    const NetworkSpec spec{2, {{3, Activation::tanh}, {1, Activation::linear}}};
    Model first = create_model(spec, 19);
    Model second = create_model(spec, 19);
    const Dataset data{4, 2, 1,
                       {0.0F, 0.0F, 0.0F, 1.0F, 1.0F, 0.0F, 1.0F, 1.0F},
                       {0.0F, 1.0F, 1.0F, 2.0F}};
    TrainingOptions options;
    options.epochs = 20;
    options.batch_size = 2;
    options.learning_rate = 0.03F;
    options.seed = 77;
    auto a = first.train(data, options);
    auto b = second.train(data, options);
    REQUIRE(a.has_value());
    REQUIRE(b.has_value());
    CHECK(a->initial_loss == b->initial_loss);
    CHECK(a->final_loss == b->final_loss);
    CHECK(predict(first, {0.25F, 0.75F}) == predict(second, {0.25F, 0.75F}));
    CHECK(a->final_loss < a->initial_loss);
}

TEST_CASE("SGD learns a linear map and Adam learns XOR") {
    SUBCASE("linear SGD") {
        Model model = create_model({1, {{1, Activation::linear}}}, 4);
        Dataset data{4, 1, 1, {0.0F, 1.0F, 2.0F, 3.0F}, {1.0F, 3.0F, 5.0F, 7.0F}};
        TrainingOptions options;
        options.epochs = 300;
        options.batch_size = 4;
        options.learning_rate = 0.05F;
        options.optimizer = Optimizer::sgd;
        options.shuffle = false;
        auto report = model.train(data, options);
        REQUIRE(report.has_value());
        CHECK(report->final_loss < 1.0e-5F);
        CHECK(predict(model, {4.0F})[0] == doctest::Approx(9.0F).epsilon(1e-3));
    }
    SUBCASE("nonlinear XOR Adam") {
        Model model = create_model(
            {2, {{4, Activation::tanh}, {1, Activation::sigmoid}}}, 7);
        const Dataset data{4, 2, 1,
                           {0.0F, 0.0F, 0.0F, 1.0F, 1.0F, 0.0F, 1.0F, 1.0F},
                           {0.0F, 1.0F, 1.0F, 0.0F}};
        TrainingOptions options;
        options.epochs = 2000;
        options.batch_size = 4;
        options.learning_rate = 0.03F;
        options.optimizer = Optimizer::adam;
        options.seed = 11;
        auto report = model.train(data, options);
        REQUIRE(report.has_value());
        CHECK(report->final_loss < 0.02F);
        auto outputs = model.predict_batch(data.inputs, 4);
        REQUIRE(outputs.has_value());
        for (std::size_t i = 0; i < data.targets.size(); ++i) {
            CHECK(std::abs((*outputs)[i] - data.targets[i]) < 0.2F);
        }
    }
}

TEST_CASE("save/load preserves architecture, predictions and bytes") {
    TempDir temp;
    Model model = create_model(
        {2, {{3, Activation::relu}, {2, Activation::sigmoid}}}, 912);
    const fs::path first = temp.file("first.aigen");
    const fs::path second = temp.file("second.aigen");
    REQUIRE(model.save(first).has_value());
    auto loaded_result = Model::load(first);
    REQUIRE(loaded_result.has_value());
    Model loaded = std::move(*loaded_result);
    CHECK(loaded.parameter_count() == model.parameter_count());
    REQUIRE(loaded.architecture().layers.size() == 2);
    CHECK(loaded.architecture().layers[0].activation == Activation::relu);
    CHECK(loaded.architecture().layers[1].activation == Activation::sigmoid);
    const std::vector<float> input{0.2F, -0.4F};
    CHECK(predict(loaded, input) == predict(model, input));
    REQUIRE(loaded.save(second).has_value());
    CHECK(read_bytes(first) == read_bytes(second));
    CHECK(read_bytes(first).size() == 20 + 2 * 8 + 2 * 16 +
                                    (2 * 3 + 3 + 3 * 2 + 2) * 4);
}

TEST_CASE("loader rejects malformed headers, counts and payload") {
    TempDir temp;
    const fs::path path = temp.file("bad.aigen");
    const std::vector<std::uint8_t> valid = fixture_bytes(
        1, {{1, Activation::sigmoid, {0.5F}, {0.25F}}});
    auto require_code = [&](std::vector<std::uint8_t> bytes, AiGenError code) {
        write_bytes(path, bytes);
        auto loaded = Model::load(path);
        REQUIRE(!loaded.has_value());
        check_error(loaded.error(), code);
    };

    auto bytes = valid;
    bytes[0] = 'X';
    require_code(bytes, AiGenError::invalid_model);
    bytes = valid;
    bytes[8] = 99;
    require_code(bytes, AiGenError::unsupported_version);
    bytes = valid;
    bytes[20] = 0;
    require_code(bytes, AiGenError::invalid_model);
    bytes = valid;
    bytes[24] = 99;
    require_code(bytes, AiGenError::invalid_model);
    bytes = valid;
    bytes[28] = 2;
    require_code(bytes, AiGenError::invalid_model);
    bytes = valid;
    bytes.pop_back();
    require_code(bytes, AiGenError::invalid_model);
    bytes = valid;
    bytes.push_back(0);
    require_code(bytes, AiGenError::invalid_model);
    bytes = valid;
    bytes[44] = 0;
    bytes[45] = 0;
    bytes[46] = 0xC0;
    bytes[47] = 0x7F;
    require_code(bytes, AiGenError::invalid_model);
    CHECK(Model::load(temp.file("missing.aigen")).error().code ==
          static_cast<std::int32_t>(AiGenError::io_error));
}

}  // namespace
