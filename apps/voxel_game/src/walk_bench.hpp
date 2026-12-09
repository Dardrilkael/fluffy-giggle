// Production-world walking capture. The app owns all live state and supplies
// owner-thread observations; this driver owns only timing and measurements.
// Unlike the legacy scripted benchmark, duration is REAL wall time after the
// player enters the world, never the physics-clamped frame delta.

#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <vector>

#include <ws/math/vecmath.hpp>

#include "perf.hpp"
#include "player.hpp"

namespace voxel::walk {

struct Observation {
  ws::math::Vec3 position{};
  bool grounded = false;
  std::size_t resident_chunks = 0;
  std::size_t generation_in_flight = 0;
  std::size_t mesh_queued = 0;
  std::size_t mesh_completed = 0;
  std::size_t mesh_tracked = 0;
  std::size_t gpu_meshes = 0;
  std::uint64_t generation_requests = 0;
  std::uint64_t generation_completions = 0;
  std::uint64_t generation_failures = 0;
  std::uint64_t generation_discards = 0;
  std::uint64_t unloads = 0;
};

struct Config {
  double seconds = 600.0;
  double warmup_seconds = 3.0;
  bool print_header = true;
};

struct Summary {
  double elapsed_seconds = 0.0;
  double measured_seconds = 0.0;
  std::uint64_t frames = 0;
  std::uint64_t wall_hitches_over_50_ms = 0;
  std::size_t gpu_samples = 0;
  float travelled_xz = 0.0f;
  float delta_x = 0.0f;
  float delta_z = 0.0f;
  float max_wall_ms = 0.0f;
  perf::FrameTimeWindow::Percentiles update{};
  perf::FrameTimeWindow::Percentiles wall{};
  perf::FrameTimeWindow::Percentiles gpu{};
  Observation last{};
};

class Driver {
 public:
  void start(const Config& config) {
    cfg_ = config;
    started_ = true;
    finished_ = false;
    elapsed_ = 0.0;
    next_report_ = cfg_.warmup_seconds + 1.0;
    report_frames_ = 0;
    report_update_ms_ = 0.0;
    report_wall_ms_ = 0.0;
    report_max_wall_ms_ = 0.0;
    report_upload_bytes_ = 0;
    total_frames_ = 0;
    wall_hitches_ = 0;
    travelled_xz_ = 0.0f;
    max_wall_ms_ = 0.0f;
    update_ms_.clear();
    wall_ms_.clear();
    gpu_ms_.clear();
    update_ms_.reserve(static_cast<std::size_t>(cfg_.seconds * 240.0) + 1u);
    wall_ms_.reserve(static_cast<std::size_t>(cfg_.seconds * 240.0) + 1u);
    gpu_ms_.reserve(static_cast<std::size_t>(cfg_.seconds * 240.0) + 1u);
    first_position_ = {};
    previous_position_ = {};
    have_position_ = false;
    last_ = {};
    if (cfg_.print_header) {
      std::printf(
          "walk,sec,x,y,z,grounded,resident,gen_in_flight,gen_requests,"
          "gen_completions,gen_failures,gen_discards,unloads,mesh_queued,"
          "mesh_completed,mesh_tracked,gpu_meshes,update_avg_ms,wall_avg_ms,"
          "wall_max_ms,upload_bytes\n");
      std::fflush(stdout);
    }
  }

  [[nodiscard]] Player::MoveInput input() const noexcept {
    Player::MoveInput input{};
    if (!running()) return input;
    input.forward = true;
    // Ordinary voxel traversal needs jumps for one-cell steps. Holding jump
    // never changes yaw or the requested horizontal direction.
    input.jump = true;
    return input;
  }

  void frame(double wall_dt, const perf::FrameTimings& timings,
             const Observation& observation) {
    if (!running()) return;
    if (!std::isfinite(wall_dt) || wall_dt < 0.0) wall_dt = 0.0;
    elapsed_ += wall_dt;
    last_ = observation;
    if (have_position_) {
      const float dx = observation.position.x - previous_position_.x;
      const float dz = observation.position.z - previous_position_.z;
      travelled_xz_ += std::sqrt(dx * dx + dz * dz);
    } else {
      first_position_ = observation.position;
      have_position_ = true;
    }
    previous_position_ = observation.position;

    if (elapsed_ < cfg_.warmup_seconds ||
        (cfg_.warmup_seconds > 0.0 && elapsed_ == cfg_.warmup_seconds)) {
      return;
    }
    ++total_frames_;
    ++report_frames_;
    update_ms_.push_back(timings.total_ms);
    wall_ms_.push_back(timings.wall_frame_ms);
    if (timings.gpu_frame_valid) gpu_ms_.push_back(timings.gpu_frame_ms);
    max_wall_ms_ = std::max(max_wall_ms_, timings.wall_frame_ms);
    report_max_wall_ms_ = std::max(report_max_wall_ms_, timings.wall_frame_ms);
    if (timings.wall_frame_ms > 50.0f) ++wall_hitches_;
    report_update_ms_ += timings.total_ms;
    report_wall_ms_ += timings.wall_frame_ms;
    report_upload_bytes_ += timings.upload_bytes;

    if (elapsed_ >= next_report_) {
      const float count = static_cast<float>(report_frames_);
      const auto& p = observation.position;
      std::printf(
          "walk,%.1f,%.3f,%.3f,%.3f,%u,%zu,%zu,%llu,%llu,%llu,%llu,%llu,"
          "%zu,%zu,%zu,%zu,%.3f,%.3f,%.3f,%llu\n",
          elapsed_, p.x, p.y, p.z, observation.grounded ? 1u : 0u,
          observation.resident_chunks, observation.generation_in_flight,
          static_cast<unsigned long long>(observation.generation_requests),
          static_cast<unsigned long long>(observation.generation_completions),
          static_cast<unsigned long long>(observation.generation_failures),
          static_cast<unsigned long long>(observation.generation_discards),
          static_cast<unsigned long long>(observation.unloads),
          observation.mesh_queued, observation.mesh_completed,
          observation.mesh_tracked, observation.gpu_meshes,
          report_update_ms_ / count, report_wall_ms_ / count,
          report_max_wall_ms_,
          static_cast<unsigned long long>(report_upload_bytes_));
      std::fflush(stdout);
      next_report_ += 1.0;
      report_frames_ = 0;
      report_update_ms_ = 0.0;
      report_wall_ms_ = 0.0;
      report_max_wall_ms_ = 0.0f;
      report_upload_bytes_ = 0;
    }
  }

  [[nodiscard]] bool running() const noexcept {
    return started_ && !finished_ && elapsed_ < cfg_.seconds;
  }

  [[nodiscard]] double elapsed_seconds() const noexcept { return elapsed_; }

  [[nodiscard]] Summary summary() const {
    Summary result;
    result.elapsed_seconds = elapsed_;
    result.measured_seconds = std::max(0.0, elapsed_ - cfg_.warmup_seconds);
    result.frames = total_frames_;
    result.wall_hitches_over_50_ms = wall_hitches_;
    result.gpu_samples = gpu_ms_.size();
    result.travelled_xz = travelled_xz_;
    if (have_position_) {
      result.delta_x = last_.position.x - first_position_.x;
      result.delta_z = last_.position.z - first_position_.z;
    }
    result.max_wall_ms = max_wall_ms_;
    result.update = percentiles(update_ms_);
    result.wall = percentiles(wall_ms_);
    result.gpu = percentiles(gpu_ms_);
    result.last = last_;
    return result;
  }

  void finish() {
    if (!started_ || finished_) return;
    const Summary result = summary();
    std::printf(
        "walk:summary,elapsed_s=%.3f,measured_s=%.3f,frames=%llu,"
        "travelled_xz=%.3f,delta_x=%.3f,delta_z=%.3f,"
        "wall_p50_ms=%.3f,wall_p95_ms=%.3f,wall_p99_ms=%.3f,"
        "wall_max_ms=%.3f,wall_over_50_ms=%llu,"
        "update_p50_ms=%.3f,update_p95_ms=%.3f,update_p99_ms=%.3f,"
        "gpu_n=%zu,gpu_p50_ms=%.3f,gpu_p95_ms=%.3f,gpu_p99_ms=%.3f,"
        "resident=%zu,gen_in_flight=%zu,mesh_queued=%zu,mesh_completed=%zu,"
        "gen_requests=%llu,gen_completions=%llu,gen_failures=%llu,"
        "gen_discards=%llu,unloads=%llu\n",
        result.elapsed_seconds, result.measured_seconds,
        static_cast<unsigned long long>(result.frames), result.travelled_xz,
        result.delta_x, result.delta_z, result.wall.p50_ms, result.wall.p95_ms,
        result.wall.p99_ms, result.max_wall_ms,
        static_cast<unsigned long long>(result.wall_hitches_over_50_ms),
        result.update.p50_ms, result.update.p95_ms, result.update.p99_ms,
        result.gpu_samples, result.gpu.p50_ms, result.gpu.p95_ms,
        result.gpu.p99_ms, result.last.resident_chunks,
        result.last.generation_in_flight, result.last.mesh_queued,
        result.last.mesh_completed,
        static_cast<unsigned long long>(result.last.generation_requests),
        static_cast<unsigned long long>(result.last.generation_completions),
        static_cast<unsigned long long>(result.last.generation_failures),
        static_cast<unsigned long long>(result.last.generation_discards),
        static_cast<unsigned long long>(result.last.unloads));
    std::fflush(stdout);
    finished_ = true;
  }

 private:
  [[nodiscard]] static perf::FrameTimeWindow::Percentiles percentiles(
      std::vector<float> ordered) {
    perf::FrameTimeWindow::Percentiles result{};
    if (ordered.empty()) return result;
    std::sort(ordered.begin(), ordered.end());
    const auto nearest_rank = [&ordered](double percentile) {
      const double rank = std::ceil(percentile *
                                    static_cast<double>(ordered.size()));
      return ordered[static_cast<std::size_t>(rank > 0.0 ? rank - 1.0 : 0.0)];
    };
    result.p50_ms = nearest_rank(0.50);
    result.p95_ms = nearest_rank(0.95);
    result.p99_ms = nearest_rank(0.99);
    return result;
  }

  Config cfg_{};
  bool started_ = false;
  bool finished_ = false;
  double elapsed_ = 0.0;
  double next_report_ = 0.0;
  std::uint32_t report_frames_ = 0;
  double report_update_ms_ = 0.0;
  double report_wall_ms_ = 0.0;
  float report_max_wall_ms_ = 0.0f;
  std::uint64_t report_upload_bytes_ = 0;
  std::uint64_t total_frames_ = 0;
  std::uint64_t wall_hitches_ = 0;
  float travelled_xz_ = 0.0f;
  float max_wall_ms_ = 0.0f;
  ws::math::Vec3 first_position_{};
  ws::math::Vec3 previous_position_{};
  bool have_position_ = false;
  Observation last_{};
  std::vector<float> update_ms_;
  std::vector<float> wall_ms_;
  std::vector<float> gpu_ms_;
};

}  // namespace voxel::walk
