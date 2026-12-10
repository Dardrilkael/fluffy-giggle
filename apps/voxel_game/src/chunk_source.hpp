// Worker-owned chunk acquisition. A source may load durable cells or generate
// them; the streamer adopts only the returned owned result on the owner thread.
#pragma once

#include <cstdint>
#include <functional>

#include <ws/core/result.hpp>
#include <ws/jobs/job_system.hpp>
#include <ws/world/coords.hpp>

#include "world.hpp"

namespace voxel {

using ChunkGenerator = std::function<ws::core::Result<Chunk>(
    ws::world::ChunkCoord, const ws::jobs::CancelToken&)>;

enum class ChunkOrigin : std::uint8_t {
  generated = 0,
  saved = 1,
};

struct ChunkLoad {
  Chunk chunk;
  ChunkOrigin origin = ChunkOrigin::generated;
};

using ChunkLoader = std::function<ws::core::Result<ChunkLoad>(
    ws::world::ChunkCoord, const ws::jobs::CancelToken&)>;

}  // namespace voxel
