// The ws::ai_gen command-line front end. Argument and strict CSV handling
// live here; architecture, training, inference and model files live in the lib.

#include "architecture_json.hpp"
#include "data_io.hpp"
#include "interrupt.hpp"

#include <ws/ai_gen/ai_gen.hpp>

#include <charconv>
#include <cmath>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

namespace {

using ws::ai_gen::Activation;
using ws::ai_gen::Architecture;
using ws::ai_gen::ClassOutput;
using ws::ai_gen::Dataset;
using ws::ai_gen::ImageOutput;
using ws::ai_gen::Model;
using ws::ai_gen::MultimodalDataset;
using ws::ai_gen::MultimodalInputs;
using ws::ai_gen::MultimodalSpec;
using ws::ai_gen::NetworkSpec;
using ws::ai_gen::Optimizer;
using ws::ai_gen::RunOptions;
using ws::ai_gen::TrainingData;
using ws::ai_gen::TrainingOptions;
using ws::ai_gen::TrainingSession;

namespace fs = std::filesystem;

void print_usage(std::ostream& out) {
    out <<
        "usage:\n"
        "  ai_gen_trainer train --data FILE --model FILE\n"
        "                       (--layers N,N,... --activations NAME,... |\n"
        "                        --architecture FILE.json)\n"
        "                       [--optimizer adam|sgd] [--learning-rate X]\n"
        "                       [--epochs N] [--batch-size N] [--seed N]\n"
        "                       [--no-shuffle] [--checkpoint FILE]\n"
        "                       [--stop-after-batches N]\n"
        "  ai_gen_trainer resume --checkpoint FILE --data FILE --model FILE\n"
        "                        --epochs N\n"
        "  ai_gen_trainer predict --model FILE --data FILE [--output FILE|-]\n"
        "                         [--probabilities]\n"
        "  ai_gen_trainer info (--model FILE | --checkpoint FILE)\n"
        "\n"
        "--layers includes the input and output widths. There is one activation\n"
        "per non-input layer: linear, relu, sigmoid or tanh. JSON architectures\n"
        "select image, text or hybrid models. CSV is headerless: flat NCHW image\n"
        "inputs, integer token IDs, then an integer class ID or flat image/vector\n"
        "targets. Prediction CSV omits targets and output defaults to stdout.\n"
        "Class predictions print one ID per row unless --probabilities is given.\n"
        "The checkpoint defaults to the model path with .aigenckpt extension.\n"
        "Ctrl+C finishes the current batch and saves before exiting with code 3;\n"
        "a second Ctrl+C terminates immediately and can forfeit that checkpoint.\n"
        "CSV accepts LF/CRLF but no headers, blank lines, quoting or whitespace.\n"
        "Exit codes: 0 success, 1 data/model/training/I-O failure, 2 usage,\n"
        "3 graceful Ctrl+C stop (checkpoint and model saved).\n";
}

struct Options {
    std::map<std::string, std::string> values;
    std::set<std::string> flags;

    [[nodiscard]] const std::string* get(std::string_view name) const {
        const auto found = values.find(std::string{name});
        return found == values.end() ? nullptr : &found->second;
    }
};

bool parse_options(const std::vector<std::string>& args,
                   const std::set<std::string>& value_options,
                   const std::set<std::string>& flag_options,
                   Options& parsed) {
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string& arg = args[i];
        if (flag_options.contains(arg)) {
            if (!parsed.flags.insert(arg).second) {
                std::cerr << "error: duplicate option '" << arg << "'\n";
                return false;
            }
            continue;
        }
        if (!value_options.contains(arg)) {
            std::cerr << "error: unknown option or positional argument '" << arg
                      << "'\n";
            return false;
        }
        if (parsed.values.contains(arg)) {
            std::cerr << "error: duplicate option '" << arg << "'\n";
            return false;
        }
        if (i + 1 == args.size()) {
            std::cerr << "error: option '" << arg << "' needs a value\n";
            return false;
        }
        parsed.values.emplace(arg, args[++i]);
    }
    return true;
}

bool require_options(const Options& options,
                     std::initializer_list<std::string_view> names) {
    bool valid = true;
    for (const std::string_view name : names) {
        if (options.get(name) == nullptr) {
            std::cerr << "error: required option '" << name << "' is missing\n";
            valid = false;
        }
    }
    return valid;
}

bool parse_positive_size(std::string_view text, std::size_t& value) {
    std::uint64_t parsed = 0;
    const auto result = std::from_chars(text.data(), text.data() + text.size(), parsed);
    if (text.empty() || result.ec != std::errc{} ||
        result.ptr != text.data() + text.size() || parsed == 0 ||
        parsed > std::numeric_limits<std::size_t>::max()) {
        return false;
    }
    value = static_cast<std::size_t>(parsed);
    return true;
}

bool parse_u64(std::string_view text, std::uint64_t& value) {
    const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
    return !text.empty() && result.ec == std::errc{} &&
           result.ptr == text.data() + text.size();
}

bool parse_positive_float(std::string_view text, float& value) {
    const auto result = std::from_chars(text.data(), text.data() + text.size(), value,
                                        std::chars_format::general);
    return !text.empty() && result.ec == std::errc{} &&
           result.ptr == text.data() + text.size() && std::isfinite(value) &&
           value > 0.0F;
}

std::vector<std::string_view> split_list(std::string_view text) {
    std::vector<std::string_view> fields;
    std::size_t first = 0;
    while (true) {
        const std::size_t comma = text.find(',', first);
        fields.push_back(text.substr(first, comma - first));
        if (comma == std::string_view::npos) break;
        first = comma + 1;
    }
    return fields;
}

bool parse_layers(std::string_view text, NetworkSpec& spec) {
    const auto fields = split_list(text);
    if (fields.size() < 2 || !parse_positive_size(fields.front(), spec.input_size)) {
        return false;
    }
    spec.layers.clear();
    spec.layers.reserve(fields.size() - 1);
    for (std::size_t i = 1; i < fields.size(); ++i) {
        std::size_t units = 0;
        if (!parse_positive_size(fields[i], units)) return false;
        spec.layers.push_back(ws::ai_gen::LayerSpec{units, Activation::linear});
    }
    return true;
}

bool parse_activations(std::string_view text, NetworkSpec& spec) {
    const auto fields = split_list(text);
    if (fields.size() != spec.layers.size()) return false;
    for (std::size_t i = 0; i < fields.size(); ++i) {
        auto activation = ws::ai_gen::parse_activation(fields[i]);
        if (!activation) {
            std::cerr << "error: " << activation.error().message << '\n';
            return false;
        }
        spec.layers[i].activation = *activation;
    }
    return true;
}

ws::core::unexpected<ws::core::Error> app_error(std::string message) {
    return ws::core::fail(1, "ai_gen_trainer", std::move(message));
}

bool parse_csv_float(std::string_view text, float& value) {
    const auto result = std::from_chars(text.data(), text.data() + text.size(), value,
                                        std::chars_format::general);
    return !text.empty() && result.ec == std::errc{} &&
           result.ptr == text.data() + text.size() && std::isfinite(value);
}

ws::core::Result<std::vector<float>> read_csv(const fs::path& path,
                                               std::size_t columns,
                                               std::size_t& rows) {
    rows = 0;
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        return app_error("cannot open CSV file: " + path.string());
    }
    std::vector<float> values;
    std::string line;
    std::size_t line_number = 0;
    while (std::getline(input, line)) {
        ++line_number;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) {
            return app_error(path.string() + ":" + std::to_string(line_number) +
                             ": blank lines are not allowed");
        }
        if (line.find('"') != std::string::npos) {
            return app_error(path.string() + ":" + std::to_string(line_number) +
                             ": quoted CSV is not supported");
        }
        std::size_t column = 0;
        for (const std::string_view field : split_list(line)) {
            if (column == columns) {
                return app_error(path.string() + ":" + std::to_string(line_number) +
                                 ": too many columns (expected " +
                                 std::to_string(columns) + ")");
            }
            float value = 0.0F;
            if (!parse_csv_float(field, value)) {
                return app_error(path.string() + ":" + std::to_string(line_number) +
                                 ": invalid finite number in column " +
                                 std::to_string(column + 1));
            }
            values.push_back(value);
            ++column;
        }
        if (column != columns) {
            return app_error(path.string() + ":" + std::to_string(line_number) +
                             ": expected " + std::to_string(columns) +
                             " columns, got " + std::to_string(column));
        }
        ++rows;
    }
    if (input.bad()) {
        return app_error("failed while reading CSV file: " + path.string());
    }
    if (rows == 0) {
        return app_error("CSV file contains no samples: " + path.string());
    }
    return values;
}

void print_error(const ws::core::Error& error) {
    std::cerr << "error: " << error.category << ": " << error.message << '\n';
}

bool write_predictions(std::ostream& output, const std::vector<float>& values,
                       std::size_t output_size) {
    output << std::setprecision(std::numeric_limits<float>::max_digits10);
    for (std::size_t i = 0; i < values.size(); i += output_size) {
        for (std::size_t c = 0; c < output_size; ++c) {
            if (c != 0) output << ',';
            output << values[i + c];
        }
        output << '\n';
    }
    output.flush();
    return output.good();
}

void print_shape(const ws::ai_gen::ImageShape& shape) {
    std::cout << shape.channels << ',' << shape.height << ',' << shape.width;
}

void print_dense_layers(const std::vector<ws::ai_gen::LayerSpec>& layers,
                        std::string_view prefix = "layer") {
    for (std::size_t i = 0; i < layers.size(); ++i) {
        std::cout << prefix << ' ' << i + 1 << ": units=" << layers[i].units
                  << " activation="
                  << ws::ai_gen::activation_name(layers[i].activation) << '\n';
    }
}

void print_architecture(const Architecture& architecture, std::size_t parameters) {
    if (const auto* dense = std::get_if<NetworkSpec>(&architecture)) {
        std::cout << "inputs: " << dense->input_size << '\n'
                  << "layers: " << dense->layers.size() << '\n'
                  << "parameters: " << parameters << '\n';
        print_dense_layers(dense->layers);
        std::cout << "loss: mse\n";
        return;
    }
    const auto& spec = std::get<MultimodalSpec>(architecture);
    if (spec.image) {
        std::cout << "image_input: ";
        print_shape(spec.image->input);
        std::cout << "\nimage_layers: " << spec.image->layers.size() << '\n';
        for (std::size_t i = 0; i < spec.image->layers.size(); ++i) {
            std::cout << "image layer " << i + 1 << ": ";
            if (const auto* conv = std::get_if<ws::ai_gen::Conv2DSpec>(
                    &spec.image->layers[i])) {
                std::cout << "conv2d output_channels=" << conv->output_channels
                          << " kernel=" << conv->kernel_height << ',' << conv->kernel_width
                          << " stride=" << conv->stride_height << ',' << conv->stride_width
                          << " padding=" << conv->padding_height << ',' << conv->padding_width
                          << " activation="
                          << ws::ai_gen::activation_name(conv->activation) << '\n';
            } else {
                const auto& pool = std::get<ws::ai_gen::Pool2DSpec>(spec.image->layers[i]);
                std::cout << (pool.kind == ws::ai_gen::PoolKind::max ? "max_pool"
                                                                     : "average_pool")
                          << " kernel=" << pool.kernel_height << ',' << pool.kernel_width
                          << " stride=" << pool.stride_height << ',' << pool.stride_width
                          << '\n';
            }
        }
    }
    if (spec.text) {
        std::cout << "text_input: vocabulary=" << spec.text->vocabulary_size
                  << " sequence_length=" << spec.text->sequence_length
                  << " embedding_size=" << spec.text->embedding_size << '\n';
    }
    std::cout << "trunk_layers: " << spec.trunk.size() << '\n';
    print_dense_layers(spec.trunk, "trunk layer");
    if (const auto* classes = std::get_if<ClassOutput>(&spec.output)) {
        std::cout << "output: classes=" << classes->classes << "\nloss: cross_entropy\n";
    } else {
        std::cout << "output: image=";
        print_shape(std::get<ImageOutput>(spec.output).shape);
        std::cout << "\nloss: mse\n";
    }
    std::cout << "parameters: " << parameters << '\n';
}

std::string_view status_name(ws::ai_gen::TrainingStatus status) {
    switch (status) {
        case ws::ai_gen::TrainingStatus::ready: return "ready";
        case ws::ai_gen::TrainingStatus::running: return "running";
        case ws::ai_gen::TrainingStatus::stopped: return "stopped";
        case ws::ai_gen::TrainingStatus::completed: return "completed";
        case ws::ai_gen::TrainingStatus::failed: return "failed";
    }
    return "unknown";
}

int command_info(const std::vector<std::string>& args) {
    Options options;
    if (!parse_options(args, {"--model", "--checkpoint"}, {}, options)) {
        print_usage(std::cerr);
        return 2;
    }
    const bool has_model = options.get("--model") != nullptr;
    const bool has_checkpoint = options.get("--checkpoint") != nullptr;
    if (has_model == has_checkpoint) {
        std::cerr << "error: info needs exactly one of --model or --checkpoint\n";
        return 2;
    }
    if (has_model) {
        auto loaded = Model::load(*options.get("--model"));
        if (!loaded) {
            print_error(loaded.error());
            return 1;
        }
        print_architecture(loaded->spec(), loaded->parameter_count());
        return 0;
    }
    auto loaded = TrainingSession::inspect_checkpoint(*options.get("--checkpoint"));
    if (!loaded) {
        print_error(loaded.error());
        return 1;
    }
    print_architecture(loaded->architecture, loaded->parameter_count);
    const auto& training = loaded->options;
    const auto& progress = loaded->progress;
    std::cout << "optimizer: " << (training.optimizer == Optimizer::adam ? "adam" : "sgd")
              << "\nlearning_rate: " << training.learning_rate
              << "\nbatch_size: " << training.batch_size
              << "\nshuffle: " << (training.shuffle ? "true" : "false")
              << "\nseed: " << training.seed
              << "\nstatus: " << status_name(progress.status)
              << "\ncompleted_epochs: " << progress.completed_epochs
              << "\nnext_batch: " << progress.next_batch
              << "\nbatches_per_epoch: " << progress.batches_per_epoch
              << "\ncompleted_batches: " << progress.completed_batches
              << "\noptimizer_step: " << progress.optimizer_step
              << "\ndataset_sha256: " << std::hex << std::setfill('0');
    for (const std::uint8_t byte : loaded->dataset_fingerprint) {
        std::cout << std::setw(2) << static_cast<unsigned int>(byte);
    }
    std::cout << std::dec << std::setfill(' ') << '\n';
    return 0;
}

ws::core::Result<TrainingData> read_training_data(const fs::path& path,
                                                  const Architecture& architecture) {
    if (const auto* dense = std::get_if<NetworkSpec>(&architecture)) {
        std::size_t rows = 0;
        auto values = read_csv(path, dense->input_size + dense->layers.back().units, rows);
        if (!values) return ws::core::unexpected<ws::core::Error>(std::move(values.error()));
        Dataset dataset;
        dataset.rows = rows;
        dataset.input_size = dense->input_size;
        dataset.output_size = dense->layers.back().units;
        dataset.inputs.resize(rows * dataset.input_size);
        dataset.targets.resize(rows * dataset.output_size);
        const std::size_t stride = dataset.input_size + dataset.output_size;
        for (std::size_t r = 0; r < rows; ++r) {
            for (std::size_t c = 0; c < dataset.input_size; ++c) {
                dataset.inputs[r * dataset.input_size + c] = (*values)[r * stride + c];
            }
            for (std::size_t c = 0; c < dataset.output_size; ++c) {
                dataset.targets[r * dataset.output_size + c] =
                    (*values)[r * stride + dataset.input_size + c];
            }
        }
        return TrainingData{std::move(dataset)};
    }
    auto dataset = read_multimodal_csv(path, std::get<MultimodalSpec>(architecture), true);
    if (!dataset) return ws::core::unexpected<ws::core::Error>(std::move(dataset.error()));
    return TrainingData{std::move(*dataset)};
}

int command_predict(const std::vector<std::string>& args) {
    Options options;
    if (!parse_options(args, {"--model", "--data", "--output"},
                       {"--probabilities"}, options) ||
        !require_options(options, {"--model", "--data"})) {
        print_usage(std::cerr);
        return 2;
    }
    auto loaded = Model::load(*options.get("--model"));
    if (!loaded) {
        print_error(loaded.error());
        return 1;
    }
    Model model = std::move(*loaded);
    std::vector<float> predictions;
    std::vector<std::uint32_t> classes;
    if (const auto* dense = std::get_if<NetworkSpec>(&model.spec())) {
        if (options.flags.contains("--probabilities")) {
            std::cerr << "error: --probabilities requires a class-output model\n";
            return 2;
        }
        std::size_t rows = 0;
        auto inputs = read_csv(*options.get("--data"), dense->input_size, rows);
        if (!inputs) {
            print_error(inputs.error());
            return 1;
        }
        auto result = model.predict_batch(*inputs, rows);
        if (!result) {
            print_error(result.error());
            return 1;
        }
        predictions = std::move(*result);
    } else {
        const auto& spec = std::get<MultimodalSpec>(model.spec());
        auto data = read_multimodal_csv(*options.get("--data"), spec, false);
        if (!data) {
            print_error(data.error());
            return 1;
        }
        const bool class_output = std::holds_alternative<ClassOutput>(spec.output);
        if (options.flags.contains("--probabilities") && !class_output) {
            std::cerr << "error: --probabilities requires a class-output model\n";
            return 2;
        }
        if (class_output && !options.flags.contains("--probabilities")) {
            auto result = model.predict_classes(data->inputs);
            if (!result) {
                print_error(result.error());
                return 1;
            }
            classes = std::move(*result);
        } else {
            auto result = model.predict_batch(data->inputs);
            if (!result) {
                print_error(result.error());
                return 1;
            }
            predictions = std::move(*result);
        }
    }

    const auto write = [&](std::ostream& output) {
        if (!classes.empty()) {
            for (const std::uint32_t value : classes) output << value << '\n';
            output.flush();
            return output.good();
        }
        return write_predictions(output, predictions, model.output_size());
    };
    const std::string output_path = options.get("--output") != nullptr
                                        ? *options.get("--output")
                                        : "-";
    if (output_path == "-") {
        if (!write(std::cout)) {
            std::cerr << "error: failed writing predictions to stdout\n";
            return 1;
        }
        return 0;
    }
    std::ofstream output(output_path, std::ios::binary | std::ios::trunc);
    if (!output) {
        std::cerr << "error: cannot create prediction file: " << output_path << '\n';
        return 1;
    }
    if (!write(output)) {
        std::cerr << "error: failed writing prediction file: " << output_path << '\n';
        return 1;
    }
    return 0;
}

fs::path default_checkpoint_path(const fs::path& model_path) {
    fs::path checkpoint = model_path;
    checkpoint.replace_extension(".aigenckpt");
    return checkpoint;
}

int run_and_save(TrainingSession& session, std::size_t epochs,
                 const fs::path& model_path, const fs::path& checkpoint_path,
                 std::size_t max_batches = 0) {
    if (!install_interrupt_handler()) {
        std::cerr << "error: could not install the Ctrl+C handler\n";
        return 1;
    }
    RunOptions run_options;
    run_options.max_batches = max_batches;
    run_options.stop_requested = [] { return interrupt_requested(); };
    std::cout << "training_started" << std::endl;
    auto report = session.run(epochs, std::move(run_options));
    restore_interrupt_handler();
    if (!report) {
        print_error(report.error());
        return 1;
    }
    if (const auto status = session.save_checkpoint(checkpoint_path); !status) {
        std::cerr << "error: training stopped but the checkpoint was NOT replaced\n";
        print_error(status.error());
        return 1;
    }
    if (const auto status = session.save_model(model_path); !status) {
        std::cerr << "error: checkpoint saved, but the inference model was NOT saved\n";
        print_error(status.error());
        return 1;
    }
    auto model = session.model();
    if (!model) {
        print_error(model.error());
        return 1;
    }
    std::cout << std::setprecision(std::numeric_limits<float>::max_digits10)
              << "parameters: " << model->get().parameter_count() << '\n';
    if (report->loss_kind == ws::ai_gen::LossKind::mse) {
        std::cout << "initial_mse: " << report->initial_loss
                  << "\nfinal_mse: " << report->final_loss << '\n';
    } else {
        std::cout << "initial_loss: " << report->initial_loss
                  << "\nfinal_loss: " << report->final_loss << '\n';
    }
    std::cout << "status: " << status_name(report->status)
              << "\ncompleted_epochs: " << report->progress.completed_epochs
              << "\nnext_batch: " << report->progress.next_batch
              << "\ncompleted_batches: " << report->progress.completed_batches
              << "\nmodel: " << model_path.string()
              << "\ncheckpoint: " << checkpoint_path.string() << '\n';
    if (report->status == ws::ai_gen::TrainingStatus::stopped) {
        std::cout << "resume: ai_gen_trainer resume --checkpoint \""
                  << checkpoint_path.string() << "\" --data TRAIN.csv --model \""
                  << model_path.string() << "\" --epochs N\n";
    }
    return interrupt_requested() ? 3 : 0;
}

int command_train(const std::vector<std::string>& args) {
    Options options;
    if (!parse_options(args,
                       {"--data", "--model", "--layers", "--activations",
                        "--architecture", "--optimizer", "--learning-rate", "--epochs",
                        "--batch-size", "--seed", "--checkpoint", "--stop-after-batches"},
                       {"--no-shuffle"}, options) ||
        !require_options(options, {"--data", "--model"})) {
        print_usage(std::cerr);
        return 2;
    }
    const bool json = options.get("--architecture") != nullptr;
    const bool dense = options.get("--layers") != nullptr ||
                       options.get("--activations") != nullptr;
    if (json == dense) {
        std::cerr << "error: choose --architecture or --layers plus --activations\n";
        return 2;
    }

    TrainingOptions training;
    if (const std::string* value = options.get("--optimizer")) {
        if (*value == "sgd") {
            training.optimizer = Optimizer::sgd;
        } else if (*value == "adam") {
            training.optimizer = Optimizer::adam;
        } else {
            std::cerr << "error: --optimizer expects adam or sgd\n";
            return 2;
        }
    }
    if (const std::string* value = options.get("--learning-rate");
        value != nullptr && !parse_positive_float(*value, training.learning_rate)) {
        std::cerr << "error: --learning-rate expects a positive finite float\n";
        return 2;
    }
    if (const std::string* value = options.get("--epochs");
        value != nullptr && !parse_positive_size(*value, training.epochs)) {
        std::cerr << "error: --epochs expects a positive integer\n";
        return 2;
    }
    if (const std::string* value = options.get("--batch-size");
        value != nullptr && !parse_positive_size(*value, training.batch_size)) {
        std::cerr << "error: --batch-size expects a positive integer\n";
        return 2;
    }
    if (const std::string* value = options.get("--seed");
        value != nullptr && !parse_u64(*value, training.seed)) {
        std::cerr << "error: --seed expects an unsigned 64-bit integer\n";
        return 2;
    }
    std::size_t max_batches = 0;
    if (const std::string* value = options.get("--stop-after-batches");
        value != nullptr && !parse_positive_size(*value, max_batches)) {
        std::cerr << "error: --stop-after-batches expects a positive integer\n";
        return 2;
    }
    training.shuffle = !options.flags.contains("--no-shuffle");

    Architecture architecture;
    if (json) {
        auto loaded = load_architecture(*options.get("--architecture"));
        if (!loaded) {
            print_error(loaded.error());
            return 1;
        }
        architecture = std::move(*loaded);
    } else {
        if (!require_options(options, {"--layers", "--activations"})) return 2;
        NetworkSpec spec;
        if (!parse_layers(*options.get("--layers"), spec) ||
            !parse_activations(*options.get("--activations"), spec)) {
            std::cerr << "error: --layers needs at least input/output positive widths and "
                         "--activations needs one valid name per non-input layer\n";
            return 2;
        }
        architecture = std::move(spec);
    }
    auto created = std::visit(
        [&](const auto& spec) { return Model::create(spec, training.seed); }, architecture);
    if (!created) {
        print_error(created.error());
        return 1;
    }
    auto data = read_training_data(*options.get("--data"), architecture);
    if (!data) {
        print_error(data.error());
        return 1;
    }
    const std::size_t rows = std::holds_alternative<Dataset>(*data)
                                 ? std::get<Dataset>(*data).rows
                                 : std::get<MultimodalDataset>(*data).inputs.rows;
    auto session = TrainingSession::create(std::move(*created), std::move(*data), training);
    if (!session) {
        print_error(session.error());
        return 1;
    }
    const fs::path model_path = *options.get("--model");
    const fs::path checkpoint_path = options.get("--checkpoint") != nullptr
                                         ? fs::path(*options.get("--checkpoint"))
                                         : default_checkpoint_path(model_path);
    std::cout << "rows: " << rows << '\n';
    return run_and_save(*session, training.epochs, model_path, checkpoint_path, max_batches);
}

int command_resume(const std::vector<std::string>& args) {
    Options options;
    if (!parse_options(args, {"--checkpoint", "--data", "--model", "--epochs"},
                       {}, options) ||
        !require_options(options, {"--checkpoint", "--data", "--model", "--epochs"})) {
        print_usage(std::cerr);
        return 2;
    }
    std::size_t epochs = 0;
    if (!parse_positive_size(*options.get("--epochs"), epochs)) {
        std::cerr << "error: --epochs expects a positive integer\n";
        return 2;
    }
    const fs::path checkpoint_path = *options.get("--checkpoint");
    auto info = TrainingSession::inspect_checkpoint(checkpoint_path);
    if (!info) {
        print_error(info.error());
        return 1;
    }
    auto data = read_training_data(*options.get("--data"), info->architecture);
    if (!data) {
        print_error(data.error());
        return 1;
    }
    auto session = TrainingSession::load_checkpoint(checkpoint_path, std::move(*data));
    if (!session) {
        print_error(session.error());
        return 1;
    }
    return run_and_save(*session, epochs, *options.get("--model"), checkpoint_path);
}

int run(int argc, char** argv) {
    if (argc < 2) {
        print_usage(std::cerr);
        return 2;
    }
    const std::string command = argv[1];
    if (command == "--help" || command == "-h" || command == "help") {
        if (argc != 2) {
            std::cerr << "error: help takes no additional arguments\n";
            return 2;
        }
        print_usage(std::cout);
        return 0;
    }
    std::vector<std::string> args;
    args.reserve(static_cast<std::size_t>(argc - 2));
    for (int i = 2; i < argc; ++i) args.emplace_back(argv[i]);
    if (args.size() == 1 && (args[0] == "--help" || args[0] == "-h")) {
        print_usage(std::cout);
        return 0;
    }
    if (command == "train") return command_train(args);
    if (command == "resume") return command_resume(args);
    if (command == "predict") return command_predict(args);
    if (command == "info") return command_info(args);
    std::cerr << "error: unknown command '" << command << "'\n";
    print_usage(std::cerr);
    return 2;
}

}  // namespace

int main(int argc, char** argv) {
    try {
        return run(argc, argv);
    } catch (const std::exception& e) {
        std::cerr << "error: ai_gen_trainer: " << e.what() << '\n';
    } catch (...) {
        std::cerr << "error: ai_gen_trainer: unknown exception\n";
    }
    return 1;
}
