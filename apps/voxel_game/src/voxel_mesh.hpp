#pragma once

// CPU-side voxel mesh data: no renderer, graphics API, GPU handle or
// platform dependency. Safe to test headlessly and pass to worker jobs.

#include <cstddef>
#include <cstdint>
#include <vector>

namespace voxel {

enum class RenderClass : std::uint8_t { opaque, cutout, liquid };
inline constexpr std::size_t kRenderClassCount = 3;

[[nodiscard]] constexpr std::size_t render_class_index(
    RenderClass render_class) noexcept {
  return static_cast<std::size_t>(render_class);
}

struct CpuMeshVertex {
  float pos[3]{};
  float normal[3]{};
  float uv[2]{};
  std::uint8_t tile = 0;
};

struct CpuMeshData {
  RenderClass render_class = RenderClass::opaque;
  std::vector<CpuMeshVertex> vertices;
  std::vector<std::uint32_t> indices;
};

struct ChunkMeshData {
  RenderClass render_class = RenderClass::opaque;
  CpuMeshData geometry;
};

}  // namespace voxel
