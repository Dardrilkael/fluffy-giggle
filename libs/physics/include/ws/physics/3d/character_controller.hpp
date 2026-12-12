// Backend-independent character controller over a static voxel grid.
// The controller owns only its pose, tuning and movement state; collision
// queries are delegated to the caller's zero-copy VoxelGrid3D view.

#pragma once

#include <ws/math/vecmath.hpp>
#include <ws/physics/3d/voxel_grid.hpp>

namespace ws::physics3d {

struct CharacterTuning {
  float half_width = 0.3f;
  float half_height = 0.9f;
  float gravity = -24.0f;
  float jump_speed = 7.75f;
  float walk_speed = 6.0f;
  float sprint_speed = 10.5f;
  // Horizontal acceleration and friction (world units / second^2).
  // Ground control is responsive; air control is deliberately weaker so
  // jumps preserve momentum instead of instantly changing direction.
  float ground_acceleration = 32.0f;
  float ground_friction = 18.0f;
  float air_acceleration = 9.0f;
  float air_drag = 1.2f;
  float max_fall = 55.0f;
  float eye_height = 1.72f;
  float mouse_sensitivity = 0.0025f;
  float collision_skin = 0.001f;
};

struct CharacterPose {
  ws::math::Vec3 position{};
  ws::math::Vec3 velocity{};
  float yaw_radians = 0.0f;
  float pitch_radians = 0.0f;
};

class CharacterController {
 public:
  [[nodiscard]] bool spawn(const ws::math::Vec3& center) noexcept;

  // Exact durable movement state. Restoring rejects non-finite components and
  // pitches outside the controller's look limits, leaves the old pose unchanged
  // on failure, and clears transient grounded/coyote/jump state on success.
  [[nodiscard]] CharacterPose pose() const noexcept;
  [[nodiscard]] bool restore_pose(const CharacterPose& pose) noexcept;

  struct MoveInput {
    bool forward = false;
    bool back = false;
    bool left = false;
    bool right = false;
    bool jump = false;
    bool sprint = false;
    float look_dx = 0.0f;
    float look_dy = 0.0f;
  };

  // Integrates movement and resolves the player's AABB against nearby
  // occupied voxels. dt is the clamped frame delta supplied by the app.
  void tick(const MoveInput& input, float dt,
            const ws::physics3d::VoxelGrid3D& grid) noexcept;

  [[nodiscard]] ws::physics3d::Aabb bounds() const noexcept;
  [[nodiscard]] ws::math::Vec3 eye_position() const noexcept;
  [[nodiscard]] ws::math::Vec3 look_direction() const noexcept;
  [[nodiscard]] float tuning_gravity() const noexcept {
    return tuning_.gravity;
  }
  [[nodiscard]] float tuning_half_height() const noexcept {
    return tuning_.half_height;
  }
  void set_mouse_sensitivity(float value) noexcept {
    tuning_.mouse_sensitivity = value;
  }
  [[nodiscard]] float mouse_sensitivity() const noexcept {
    return tuning_.mouse_sensitivity;
  }
  [[nodiscard]] ws::math::Vec3 position() const noexcept { return position_; }
  [[nodiscard]] ws::math::Vec3 velocity() const noexcept { return velocity_; }
  [[nodiscard]] bool grounded() const noexcept { return grounded_; }
  [[nodiscard]] float yaw_radians() const noexcept { return yaw_; }

 private:
  ws::math::Vec3 position_{};
  ws::math::Vec3 velocity_{};
  float yaw_ = 0.0f;
  float pitch_ = 0.0f;
  bool grounded_ = false;
  float coyote_time_ = 0.0f;
  float jump_buffer_ = 0.0f;
  CharacterTuning tuning_{};
};

}  // namespace ws::physics3d
