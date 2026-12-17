#pragma once

// Owner-thread conversion from the mesher's renderer-independent float data
// to r3d's packed chunk-local format. Indices and triangle winding pass
// through unchanged; the draw transform restores the section origin.

#include <cmath>
#include <cstdint>
#include <limits>

#include <ws/core/result.hpp>
#include <ws/ui/renderer3d.hpp>

#include "chunk_layout.hpp"
#include "voxel_mesh.hpp"

namespace voxel {

[[nodiscard]] inline ws::core::Result<ws::ui::r3d::VoxelMeshData> pack_voxel_mesh(
    const CpuMeshData& source, SectionCoord section) {
  constexpr int kBadPackedVertex = 4200;
  const auto invalid = [] {
    return ws::core::fail(kBadPackedVertex, "voxel",
                          "voxel mesh contains an unrepresentable vertex");
  };
  const auto origin = section_render_min(section);
  const auto byte = [](float value, float maximum, std::uint8_t& out) {
    if (!std::isfinite(value) || value < 0.0f || value > maximum ||
        std::trunc(value) != value) {
      return false;
    }
    out = static_cast<std::uint8_t>(value);
    return true;
  };
  const auto position = [](float value, float offset, std::uint16_t& out) {
    const float local = value - offset;
    if (!std::isfinite(local) || local < 0.0f ||
        local > static_cast<float>(std::numeric_limits<std::uint16_t>::max()) ||
        std::trunc(local) != local) {
      return false;
    }
    out = static_cast<std::uint16_t>(local);
    return true;
  };

  ws::ui::r3d::VoxelMeshData packed;
  packed.vertices.resize(source.vertices.size());
  packed.indices = source.indices;
  for (std::size_t i = 0; i < source.vertices.size(); ++i) {
    const CpuMeshVertex& input = source.vertices[i];
    ws::ui::r3d::VoxelVertex& output = packed.vertices[i];
    for (int axis = 0; axis < 3; ++axis) {
      if (!position(input.pos[axis], origin[axis], output.pos[axis])) {
        return invalid();
      }
    }
    for (int axis = 0; axis < 2; ++axis) {
      if (!byte(input.uv[axis], 255.0f, output.uv[axis])) {
        return invalid();
      }
    }
    output.tile = input.tile;
    output.ao = input.ao;
    output.light = input.light;

    int nonzero_axis = -1;
    float sign = 0.0f;
    bool axis_normal = true;
    for (int axis = 0; axis < 3; ++axis) {
      const float normal = input.normal[axis];
      if (normal == 0.0f) continue;
      if ((normal != 1.0f && normal != -1.0f) || nonzero_axis >= 0) {
        axis_normal = false;
        break;
      }
      nonzero_axis = axis;
      sign = normal;
    }
    if (!axis_normal || nonzero_axis < 0) return invalid();
    output.face = static_cast<ws::ui::r3d::VoxelFace>(
        nonzero_axis * 2 + (sign < 0.0f ? 1 : 0));
  }
  return packed;
}

}  // namespace voxel
