#include <doctest/doctest.h>

#include <ws/ai_gen/ai_gen.hpp>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace {

using namespace ws::ai_gen;
namespace fs = std::filesystem;

class TempDir {
public:
    TempDir() {
        static std::atomic<std::uint64_t> next{0};
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path_ = fs::temp_directory_path() /
                ("ws_ai_gen_session_" + std::to_string(stamp) + "_" +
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

void write_bytes(const fs::path& path, std::vector<std::uint8_t> bytes) {
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    REQUIRE(output.good());
    output.write(reinterpret_cast<const char*>(bytes.data()),
                 static_cast<std::streamsize>(bytes.size()));
    REQUIRE(output.good());
}

Model dense_model() {
    auto model = Model::create(
        NetworkSpec{2, {{3, Activation::tanh}, {2, Activation::linear}}},
        71);
    REQUIRE(model.has_value());
    return std::move(*model);
}

Dataset dense_data() {
    return Dataset{5, 2, 2,
                   {0.0F, 0.0F, 0.0F, 1.0F, 1.0F, 0.0F, 1.0F, 1.0F, 0.5F, -0.5F},
                   {0.0F, 1.0F, 1.0F, 0.0F, 0.5F, 0.5F, -0.5F, 1.5F, 0.25F, 0.75F}};
}

TrainingOptions session_options(Optimizer optimizer) {
    TrainingOptions options;
    options.epochs = 4;
    options.batch_size = 2;
    options.learning_rate = optimizer == Optimizer::adam ? 0.005F : 0.03F;
    options.optimizer = optimizer;
    options.shuffle = true;
    options.seed = 912;
    return options;
}

TEST_CASE("dense stop checkpoint resume is bitwise exact") {
    for (const Optimizer optimizer : {Optimizer::sgd, Optimizer::adam}) {
        CAPTURE(optimizer == Optimizer::adam);
        TempDir temp;
        const auto options = session_options(optimizer);
        auto reference_session = TrainingSession::create(dense_model(), dense_data(), options);
        REQUIRE(reference_session.has_value());
        auto reference_report = reference_session->run(4);
        REQUIRE(reference_report.has_value());
        CHECK(reference_report->progress.completed_batches == 12);
        REQUIRE(reference_session->save_model(temp.file("reference.aigen")).has_value());
        REQUIRE(reference_session->save_checkpoint(temp.file("reference.aigenckpt")).has_value());

        auto paused = TrainingSession::create(dense_model(), dense_data(), options);
        REQUIRE(paused.has_value());
        RunOptions limit;
        limit.max_batches = 2;
        auto stopped = paused->run(4, limit);
        REQUIRE(stopped.has_value());
        CHECK(stopped->status == TrainingStatus::stopped);
        CHECK(stopped->progress.epoch == 0);
        CHECK(stopped->progress.next_batch == 2);
        CHECK(stopped->progress.completed_batches == 2);
        REQUIRE(paused->save_checkpoint(temp.file("paused.aigenckpt")).has_value());
        const auto first_checkpoint = read_bytes(temp.file("paused.aigenckpt"));
        REQUIRE(paused->save_checkpoint(temp.file("paused.aigenckpt")).has_value());
        CHECK(read_bytes(temp.file("paused.aigenckpt")) == first_checkpoint);

        auto resumed = TrainingSession::load_checkpoint(temp.file("paused.aigenckpt"),
                                                        dense_data());
        if (!resumed.has_value()) FAIL(resumed.error().message);
        REQUIRE(resumed.has_value());
        CHECK(resumed->progress().completed_batches == 2);
        CHECK(resumed->progress().next_batch == 2);
        auto resumed_report = resumed->run(4);
        REQUIRE(resumed_report.has_value());
        CHECK(resumed_report->status == TrainingStatus::completed);
        REQUIRE(resumed->save_model(temp.file("resumed.aigen")).has_value());
        REQUIRE(resumed->save_checkpoint(temp.file("resumed.aigenckpt")).has_value());
        CHECK(read_bytes(temp.file("reference.aigen")) ==
              read_bytes(temp.file("resumed.aigen")));
        CHECK(read_bytes(temp.file("reference.aigenckpt")) ==
              read_bytes(temp.file("resumed.aigenckpt")));
    }
}

TEST_CASE("resume preserves epoch boundaries and stop latch semantics") {
    TempDir temp;
    auto options = session_options(Optimizer::adam);
    auto reference = TrainingSession::create(dense_model(), dense_data(), options);
    REQUIRE(reference.has_value());
    REQUIRE(reference->run(4).has_value());
    REQUIRE(reference->save_model(temp.file("reference.aigen")).has_value());

    auto session = TrainingSession::create(dense_model(), dense_data(), options);
    REQUIRE(session.has_value());
    session->request_stop();
    auto before_first = session->run(4);
    REQUIRE(before_first.has_value());
    CHECK(before_first->status == TrainingStatus::stopped);
    CHECK(before_first->progress.completed_batches == 0);
    CHECK(session->stop_requested());
    RunOptions one_batch;
    one_batch.max_batches = 1;
    auto latched = session->run(4, one_batch);
    REQUIRE(latched.has_value());
    CHECK(latched->progress.completed_batches == 0);
    session->reset_stop();
    CHECK(!session->stop_requested());

    RunOptions boundary;
    boundary.max_batches = 3;
    auto stopped = session->run(4, boundary);
    REQUIRE(stopped.has_value());
    CHECK(stopped->progress.completed_epochs == 1);
    CHECK(stopped->progress.next_batch == 0);
    REQUIRE(session->save_checkpoint(temp.file("boundary.aigenckpt")).has_value());
    auto resumed = TrainingSession::load_checkpoint(temp.file("boundary.aigenckpt"),
                                                    dense_data());
    if (!resumed.has_value()) FAIL(resumed.error().message);
    REQUIRE(resumed.has_value());
    REQUIRE(resumed->run(3).has_value());
    REQUIRE(resumed->save_model(temp.file("resumed.aigen")).has_value());
    CHECK(read_bytes(temp.file("reference.aigen")) ==
          read_bytes(temp.file("resumed.aigen")));
}

TEST_CASE("checkpoint rejects changed data and checksum corruption") {
    TempDir temp;
    auto session = TrainingSession::create(dense_model(), dense_data(),
                                           session_options(Optimizer::adam));
    REQUIRE(session.has_value());
    RunOptions options;
    options.max_batches = 1;
    REQUIRE(session->run(4, options).has_value());
    const fs::path path = temp.file("state.aigenckpt");
    REQUIRE(session->save_checkpoint(path).has_value());

    Dataset changed = dense_data();
    changed.inputs[0] += 0.25F;
    auto mismatched = TrainingSession::load_checkpoint(path, changed);
    INFO(mismatched.error().message);
    REQUIRE(!mismatched.has_value());
    CHECK(mismatched.error().code ==
          static_cast<std::int32_t>(AiGenError::dataset_mismatch));

    auto bytes = read_bytes(path);
    bytes[20] ^= 0x40U;
    write_bytes(temp.file("corrupt.aigenckpt"), bytes);
    auto corrupt = TrainingSession::load_checkpoint(temp.file("corrupt.aigenckpt"),
                                                    dense_data());
    REQUIRE(!corrupt.has_value());
    CHECK(corrupt.error().code ==
          static_cast<std::int32_t>(AiGenError::invalid_checkpoint));
}

TEST_CASE("same-process resume and checkpoint metadata preserve the exact state") {
    TempDir temp;
    for (const Optimizer optimizer : {Optimizer::sgd, Optimizer::adam}) {
        const auto options = session_options(optimizer);
        auto reference = TrainingSession::create(dense_model(), dense_data(), options);
        REQUIRE(reference.has_value());
        REQUIRE(reference->run(4).has_value());
        REQUIRE(reference->save_model(temp.file("same-reference.aigen")).has_value());

        auto session = TrainingSession::create(dense_model(), dense_data(), options);
        REQUIRE(session.has_value());
        RunOptions limit;
        limit.max_batches = 2;
        auto stopped = session->run(4, limit);
        REQUIRE(stopped.has_value());
        CHECK(stopped->status == TrainingStatus::stopped);
        const fs::path checkpoint = temp.file("same.aigenckpt");
        REQUIRE(session->save_checkpoint(checkpoint).has_value());
        auto info = TrainingSession::inspect_checkpoint(checkpoint);
        REQUIRE(info.has_value());
        CHECK(info->parameter_count == 17);
        CHECK(info->options.optimizer == optimizer);
        CHECK(info->options.seed == options.seed);
        CHECK(info->progress.completed_batches == 2);
        CHECK(info->progress.next_batch == 2);
        CHECK(std::holds_alternative<NetworkSpec>(info->architecture));

        // No checkpoint load: the paused owner can continue directly. Epochs
        // are still additional from completed_epochs (zero at this cursor).
        auto finished = session->run(4);
        REQUIRE(finished.has_value());
        CHECK(finished->status == TrainingStatus::completed);
        REQUIRE(session->save_model(temp.file("same-resumed.aigen")).has_value());
        CHECK(read_bytes(temp.file("same-reference.aigen")) ==
              read_bytes(temp.file("same-resumed.aigen")));

        auto complete = TrainingSession::create(dense_model(), dense_data(), options);
        REQUIRE(complete.has_value());
        RunOptions exact_limit;
        exact_limit.max_batches = 12;
        auto final_batch = complete->run(4, exact_limit);
        REQUIRE(final_batch.has_value());
        CHECK(final_batch->status == TrainingStatus::completed);
        CHECK(final_batch->progress.completed_batches == 12);
    }
}

TEST_CASE("checkpoint rejects bad framing and unsupported versions") {
    TempDir temp;
    auto session = TrainingSession::create(dense_model(), dense_data(),
                                           session_options(Optimizer::sgd));
    REQUIRE(session.has_value());
    const fs::path path = temp.file("framing.aigenckpt");
    REQUIRE(session->save_checkpoint(path).has_value());
    const auto original = read_bytes(path);

    auto truncated = original;
    truncated.pop_back();
    write_bytes(temp.file("truncated.aigenckpt"), truncated);
    CHECK(!TrainingSession::inspect_checkpoint(temp.file("truncated.aigenckpt")).has_value());

    auto trailing = original;
    trailing.push_back(0);
    write_bytes(temp.file("trailing.aigenckpt"), trailing);
    CHECK(!TrainingSession::inspect_checkpoint(temp.file("trailing.aigenckpt")).has_value());

    auto version = original;
    version[8] = 99;
    write_bytes(temp.file("version.aigenckpt"), version);
    auto unsupported = TrainingSession::inspect_checkpoint(temp.file("version.aigenckpt"));
    REQUIRE(!unsupported.has_value());
    CHECK(unsupported.error().code ==
          static_cast<std::int32_t>(AiGenError::unsupported_version));

    auto magic = original;
    magic[0] ^= 1U;
    write_bytes(temp.file("magic.aigenckpt"), magic);
    CHECK(!TrainingSession::inspect_checkpoint(temp.file("magic.aigenckpt")).has_value());
    CHECK(read_bytes(path) == original);
}

#ifdef _WIN32
TEST_CASE("failed checkpoint replacement preserves the previous complete file") {
    TempDir temp;
    auto session = TrainingSession::create(dense_model(), dense_data(),
                                           session_options(Optimizer::sgd));
    REQUIRE(session.has_value());
    const fs::path path = temp.file("replace.aigenckpt");
    REQUIRE(session->save_checkpoint(path).has_value());
    const auto original = read_bytes(path);
    RunOptions one_batch;
    one_batch.max_batches = 1;
    REQUIRE(session->run(4, one_batch).has_value());

    // MSVC's file streams do not share delete access, so the atomic replace
    // fails after the new sibling temporary has been completely written.
    std::ifstream destination_lock(path, std::ios::binary);
    REQUIRE(destination_lock.good());
    CHECK(!session->save_checkpoint(path).has_value());
    destination_lock.close();
    CHECK(read_bytes(path) == original);
    REQUIRE(session->save_checkpoint(path).has_value());
    CHECK(read_bytes(path) != original);
}
#endif

TEST_CASE("session takes ownership and rejects use after take") {
    auto session = TrainingSession::create(dense_model(), dense_data(),
                                           session_options(Optimizer::sgd));
    REQUIRE(session.has_value());
    auto inspected = session->model();
    REQUIRE(inspected.has_value());
    CHECK(inspected->get().parameter_count() == 17);
    auto model = session->take_model();
    REQUIRE(model.has_value());
    CHECK(model->output_size() == 2);
    CHECK(!session->model().has_value());
    CHECK(!session->run(1).has_value());
    CHECK(!session->save_checkpoint("unused.aigenckpt").has_value());
}

}  // namespace
