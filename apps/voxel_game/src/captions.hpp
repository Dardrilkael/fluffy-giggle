#pragma once

// A bounded visual mirror of the session's one-shot positional sounds.
// This queue is deliberately independent of the audio device bridge.
#include <array>
#include <cmath>
#include <cstddef>

#include <ws/math/vecmath.hpp>

#include "gameplay_session.hpp"
#include "localization.hpp"

namespace voxel::captions {

enum class Direction : std::uint8_t { ahead, behind, left, right };

struct Caption {
  int sound_id = -1;
  Direction direction = Direction::ahead;
  float distance = 0.0f;
  float remaining_seconds = 0.0f;
};

class Queue {
 public:
  static constexpr std::size_t kCapacity = 3;
  static constexpr float kLifetimeSeconds = 4.0f;

  void set_enabled(bool enabled) noexcept {
    enabled_ = enabled;
    if (!enabled_) clear();
  }
  [[nodiscard]] bool enabled() const noexcept { return enabled_; }

  void push(const session::SoundEvent& sound, const ws::math::Vec3& listener,
            const ws::math::Vec3& forward) noexcept {
    if (!enabled_ || (sound.id != session::Session::kSoundBreak &&
                      sound.id != session::Session::kSoundPlace)) {
      return;
    }
    const float dx = sound.x - listener.x;
    const float dz = sound.z - listener.z;
    const float horizontal = std::sqrt(dx * dx + dz * dz);
    const float length = std::sqrt(forward.x * forward.x +
                                   forward.z * forward.z);
    const float fx = length > 0.0001f ? forward.x / length : 0.0f;
    const float fz = length > 0.0001f ? forward.z / length : -1.0f;
    const float along = dx * fx + dz * fz;
    const float side = dx * -fz + dz * fx;
    Direction direction = Direction::ahead;
    if (horizontal > 0.75f) {
      if (std::abs(side) > std::abs(along)) {
        direction = side < 0.0f ? Direction::left : Direction::right;
      } else {
        direction = along < 0.0f ? Direction::behind : Direction::ahead;
      }
    }
    const float distance = std::sqrt(dx * dx +
        (sound.y - listener.y) * (sound.y - listener.y) + dz * dz);
    // Repeated events for the same action/direction refresh one row rather
    // than flooding the display. Different positional cues remain distinct.
    for (std::size_t i = 0; i < size_; ++i) {
      Caption& old = entries_[i];
      if (old.sound_id == sound.id && old.direction == direction &&
          std::abs(old.distance - distance) < 2.0f) {
        old.distance = distance;
        old.remaining_seconds = kLifetimeSeconds;
        return;
      }
    }
    if (size_ < entries_.size()) {
      ++size_;
    } else {
      for (std::size_t i = 1; i < size_; ++i) entries_[i - 1] = entries_[i];
    }
    entries_[size_ - 1] = {sound.id, direction, distance, kLifetimeSeconds};
  }

  void tick(float dt_seconds) noexcept {
    if (!std::isfinite(dt_seconds) || dt_seconds <= 0.0f) return;
    std::size_t output = 0;
    for (std::size_t i = 0; i < size_; ++i) {
      Caption entry = entries_[i];
      entry.remaining_seconds -= dt_seconds;
      if (entry.remaining_seconds > 0.0f) entries_[output++] = entry;
    }
    size_ = output;
  }

  void clear() noexcept { size_ = 0; }
  [[nodiscard]] std::size_t size() const noexcept { return size_; }
  [[nodiscard]] const Caption& operator[](std::size_t index) const noexcept {
    return entries_[index];
  }

 private:
  std::array<Caption, kCapacity> entries_{};
  std::size_t size_ = 0;
  bool enabled_ = false;
};

[[nodiscard]] inline strings::Id format_id(const Caption& caption) noexcept {
  const bool place = caption.sound_id == session::Session::kSoundPlace;
  switch (caption.direction) {
    case Direction::ahead:
      return place ? strings::Id::caption_place_ahead_format
                   : strings::Id::caption_break_ahead_format;
    case Direction::behind:
      return place ? strings::Id::caption_place_behind_format
                   : strings::Id::caption_break_behind_format;
    case Direction::left:
      return place ? strings::Id::caption_place_left_format
                   : strings::Id::caption_break_left_format;
    case Direction::right:
      return place ? strings::Id::caption_place_right_format
                   : strings::Id::caption_break_right_format;
  }
  return strings::Id::caption_break_ahead_format;
}

}  // namespace voxel::captions
