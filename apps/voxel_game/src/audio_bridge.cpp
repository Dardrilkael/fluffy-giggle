// apps/voxel_game - audio_bridge.cpp: see audio_bridge.hpp.
#include "audio_bridge.hpp"

#include <cmath>
#include <numbers>

#include <ws/core/log.hpp>

namespace voxel::audio_bridge {

// 80 ms of an exponentially decaying two-sine pair: the body
// (base_hz) plus a clangy partner - the block "tock" (bounce's synth
// pattern through the same SoundDesc seam).
[[nodiscard]] static std::vector<std::int16_t> synth_tock(
    double base_hz, double partner_hz, double decay_per_s) {
  constexpr std::uint32_t kFrames = Bridge::kRate * 80 / 1000;
  std::vector<std::int16_t> out(kFrames);
  for (std::uint32_t i = 0; i < kFrames; ++i) {
    const double t = static_cast<double>(i) / Bridge::kRate;
    const double decay = std::exp(-t * decay_per_s);
    const double attack = std::min(1.0, i / 40.0);  // ~1 ms onset
    const double tone =
        std::sin(2.0 * std::numbers::pi * base_hz * t) +
        0.5 * std::sin(2.0 * std::numbers::pi * partner_hz * t);
    out[i] = static_cast<std::int16_t>(tone * decay * attack * 11'000.0);
  }
  return out;
}

bool Bridge::init() {
  audio_ok_ = audio_.init().has_value();
  if (audio_ok_) {
    break_pcm_ = synth_tock(240.0, 610.0, 26.0);   // low, woody
    place_pcm_ = synth_tock(520.0, 1040.0, 32.0);  // brighter tick
  } else {
    ws::core::warn("voxel: audio device unavailable - running silent");
  }
  return audio_ok_;
}

void Bridge::set_listener(const ws::math::Vec3& position,
                          const ws::math::Vec3& forward) {
  if (!audio_ok_) return;
  (void)audio_.set_listener_position(position.x, position.y, position.z);
  (void)audio_.set_listener_orientation(
      forward.x, forward.y, forward.z, 0.0f, 1.0f, 0.0f);
  (void)audio_.update();
}

void Bridge::play(const session::SoundEvent& event, const World& world,
                 const ws::math::Vec3& listener) {
  if (!audio_ok_) return;
  if (event.id != session::Session::kSoundBreak &&
      event.id != session::Session::kSoundPlace) {
    return;
  }
  const auto& dry = event.id == session::Session::kSoundBreak
                       ? break_pcm_
                       : place_pcm_;
  if (dry.empty()) return;

  // Fixed stack storage: the early-reflection pass adds no heap work to
  // a break/place event. The transient AudioEngine overload copies PCM
  // into an owned OpenAL buffer before this array leaves scope.
  constexpr std::uint32_t kMaxProcessedFrames = 16384;
  std::array<std::int16_t, kMaxProcessedFrames> processed;
  const auto response =
      acoustics::room_response(world, listener, kRate);
  const auto output_frames = ws::audio::process_early_reflections(
      dry.data(), static_cast<std::uint32_t>(dry.size()), 1,
      processed.data(), kMaxProcessedFrames, response);
  if (output_frames == 0) return;

  const ws::audio::SoundDesc desc{
      processed.data(), output_frames, 1, kRate};
  const auto source = audio_.play(desc, event.gain);
  if (source.has_value()) {
    (void)audio_.set_position(*source, event.x, event.y, event.z);
  }
}

}  // namespace voxel::audio_bridge
