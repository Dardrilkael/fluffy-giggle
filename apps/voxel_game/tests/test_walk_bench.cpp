// T2.8: production walking uses real time and retains exact run statistics.
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN

#include <doctest/doctest.h>

#include "walk_bench.hpp"

namespace {

voxel::walk::Observation observation(float z) {
  voxel::walk::Observation result;
  result.position = {0.5f, 20.9f, z};
  result.grounded = true;
  result.resident_chunks = 81;
  result.generation_in_flight = 3;
  result.mesh_queued = 4;
  result.mesh_completed = 2;
  result.mesh_tracked = 20;
  result.gpu_meshes = 30;
  result.generation_requests = 100;
  result.generation_completions = 97;
  result.generation_failures = 1;
  result.generation_discards = 2;
  result.unloads = 3;
  return result;
}

voxel::perf::FrameTimings timings(float milliseconds) {
  voxel::perf::FrameTimings result;
  result.total_ms = milliseconds;
  result.wall_frame_ms = milliseconds;
  return result;
}

}  // namespace

TEST_CASE("production walk holds one direction through the normal MoveInput") {
  voxel::walk::Driver driver;
  voxel::walk::Config config;
  config.seconds = 2.0;
  config.warmup_seconds = 0.0;
  config.print_header = false;
  driver.start(config);
  const auto input = driver.input();
  CHECK(input.forward);
  CHECK(input.jump);
  CHECK_FALSE(input.back);
  CHECK_FALSE(input.left);
  CHECK_FALSE(input.right);
  CHECK_FALSE(input.sprint);
  CHECK(input.look_dx == 0.0f);
  CHECK(input.look_dy == 0.0f);
}

TEST_CASE("production walk duration and warm-up use unclamped wall time") {
  voxel::walk::Driver driver;
  voxel::walk::Config config;
  config.seconds = 5.0;
  config.warmup_seconds = 1.0;
  config.print_header = false;
  driver.start(config);

  // A 200 ms frame is clamped to 50 ms by physics. The walk must count all
  // 200 ms, otherwise a nominal ten-minute capture can run for forty minutes.
  for (int frame = 0; frame < 25; ++frame) {
    auto frame_timings = timings(10.0f + static_cast<float>(frame));
    frame_timings.wall_frame_ms = 200.0f;
    driver.frame(0.2, frame_timings, observation(-6.0f * frame * 0.2f));
  }
  CHECK_FALSE(driver.running());
  const auto result = driver.summary();
  CHECK(result.elapsed_seconds == doctest::Approx(5.0));
  CHECK(result.measured_seconds == doctest::Approx(4.0));
  CHECK(result.frames == 20u);
  CHECK(result.delta_z == doctest::Approx(-28.8f));
  CHECK(result.travelled_xz > 28.7f);
  CHECK(result.wall_hitches_over_50_ms == 20u);
  CHECK(result.max_wall_ms == 200.0f);
  CHECK(result.last.resident_chunks == 81u);
  CHECK(result.last.generation_in_flight == 3u);
  CHECK(result.last.mesh_queued == 4u);
  CHECK(result.last.mesh_completed == 2u);
  CHECK(result.last.generation_failures == 1u);
  CHECK(result.last.unloads == 3u);
}

TEST_CASE("production walk summary keeps exact all-frame percentiles") {
  voxel::walk::Driver driver;
  voxel::walk::Config config;
  config.seconds = 4.0;
  config.warmup_seconds = 0.0;
  config.print_header = false;
  driver.start(config);
  for (int frame = 1; frame <= 4; ++frame) {
    auto frame_timings = timings(static_cast<float>(frame));
    frame_timings.gpu_frame_ms = static_cast<float>(5 - frame);
    frame_timings.gpu_frame_valid = (frame & 1) != 0;
    driver.frame(1.0, frame_timings, observation(-static_cast<float>(frame)));
  }
  const auto result = driver.summary();
  CHECK(result.frames == 4u);
  CHECK(result.update.p50_ms == 2.0f);
  CHECK(result.update.p95_ms == 4.0f);
  CHECK(result.update.p99_ms == 4.0f);
  CHECK(result.wall.p50_ms == 2.0f);
  CHECK(result.wall.p95_ms == 4.0f);
  CHECK(result.gpu_samples == 2u);
  CHECK(result.gpu.p50_ms == 2.0f);
  CHECK(result.gpu.p95_ms == 4.0f);
  CHECK(result.wall_hitches_over_50_ms == 0u);
}

TEST_CASE("production walk ignores invalid elapsed samples without losing pose") {
  voxel::walk::Driver driver;
  voxel::walk::Config config;
  config.seconds = 1.0;
  config.warmup_seconds = 0.0;
  config.print_header = false;
  driver.start(config);
  driver.frame(-1.0, timings(2.0f), observation(10.0f));
  CHECK(driver.running());
  driver.frame(1.0, timings(3.0f), observation(9.0f));
  const auto result = driver.summary();
  CHECK(result.frames == 2u);
  CHECK(result.travelled_xz == doctest::Approx(1.0f));
  CHECK(result.delta_z == doctest::Approx(-1.0f));
}
