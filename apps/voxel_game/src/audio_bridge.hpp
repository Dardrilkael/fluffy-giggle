// apps/voxel_game - audio_bridge.hpp: the audio seam.
//
// Wraps voxel_audio.hpp's synthesized one-shots and the acoustics pass
// (T1.2): the engine, the break/place PCM, the listener bookkeeping
// and the early-reflection processing live here, so the gameplay
// session only queues SoundEvents. Running silent (no device) is a
// normal state - the bridge drops events then, exactly like the old
// audio_ok_ gate.
#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include <ws/audio/engine.hpp>

#include "gameplay_session.hpp"
#include "world.hpp"
#include "voxel_audio.hpp"

namespace voxel::audio_bridge {

class Bridge {
 public:
  static constexpr std::uint32_t kRate = 44'100;

  // Opens the device and synthesizes the reusable PCM. Returns false
  // when audio is unavailable (the game runs silent).
  bool init();

  [[nodiscard]] bool ok() const noexcept { return audio_ok_; }

  // The per-frame listener update (position + orientation).
  void set_listener(const ws::math::Vec3& position,
                    const ws::math::Vec3& forward);

  // Plays one queued session event through the room's early
  // reflections (voxel_audio.hpp's acoustics pass - the world decides
  // the response). Unavailable audio drops the event.
  void play(const session::SoundEvent& event, const World& world,
            const ws::math::Vec3& listener);

 private:
  bool audio_ok_ = false;
  std::vector<std::int16_t> break_pcm_;
  std::vector<std::int16_t> place_pcm_;
  ws::audio::AudioEngine audio_;
};

}  // namespace voxel::audio_bridge
