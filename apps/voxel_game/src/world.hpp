// apps/voxel_game - world.hpp: the voxel world's data model.
//
// THE DESIGN (CPU-only world data and geometry):
//   - Blocks: compact IDs for air, terrain, vegetation and ores. Rendering
//     policy and GPU mesh ownership live outside this data model.
//   - Storage: a SPARSE directory of loaded columns (ws::world's
//     ChunkDirectory). Each column contains two dense 16x64x16 sections,
//     x fastest then z then y inside a section, then section Y. Between
//     columns the world
//     is sparse and has no fixed extent - the player can walk west of
//     x=0, and loading/unloading a chunk is a directory operation, not a
//     reallocation of everything. (T2.2: this used to be one fixed
//     256x256 chunk-major volume addressed by array index.)
//   - Meshing: CPU-only per-section/render-class snapshots with greedy face
//     merging. Every vertex retains its atlas tile; class owns pass ordering.
//     A face between two occluding solid block never emits. The result
//     contains ordinary vertex/index arrays; VoxelRenderer owns GPU upload,
//     mesh replacement and draw handles.
//   - Interaction: the Amanatides & Woo DDA voxel raycast (game space)
//     for place/remove.
//
// COORDINATE FRAMES (the one real subtlety):
//   - GAME space: right-handed, +Y UP, +X east, +Z south, one block =
//     one meter. The voxel-grid collision queries, player, raycast,
//     terrain and block table all live here.
//   - RENDER space: r3d's world has +Y DOWN (the 2D convention the
//     mesh path inherited). The mesher itself emits render-space
//     geometry directly: game (gx, gy, gz) -> render (gx+0.5,
//     -(gy+0.5), -(gz+0.5)) - the 180-degree turn about the x axis
//     that swaps up/north, a PROPER rotation (det +1), so CCW winding
//     survives it. (The first build negated only y - a mirror, det
//     -1 - which mirrored the world and inverted the view's
//     horizontal handedness: the "mouse x is flipped" field report.
//     The rotation is the fix; the camera rides the same map, so only
//     the mesher and the camera builder ever spell it.)

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "chunk_layout.hpp"
#include "voxel_mesh.hpp"

#include <ws/core/result.hpp>
#include <ws/jobs/job_system.hpp>
#include <ws/world/chunk_directory.hpp>
#include <ws/world/chunk_lifecycle.hpp>
#include <ws/world/chunk_state.hpp>
#include <ws/world/coords.hpp>
#include <ws/physics/3d/voxel_grid.hpp>

namespace voxel {

// --- blocks -----------------------------------------------------------------------

enum class Block : std::uint8_t {
  air = 0,
  grass,
  dirt,
  stone,
  wood,
  sand,
  water,
  cobblestone,
  planks,
  bricks,
  glass,
  leaves,
  coal_ore,
  iron_ore,
  gravel,
  clay,
  snow,
  ice,
  sandstone,
  mud,
  mossy_stone,
  red_sand,
  basalt,
  peat,
  count_,
};

enum class Biome : std::uint8_t {
  plains = 0,
  forest,
  desert,
  mountain,
  tropical_rainforest,
  tropical_seasonal_forest,
  temperate_deciduous_forest,
  temperate_grassland,
  hot_desert,
  boreal_forest,
  tundra,
  savanna,
  alpine_meadow,
  alpine_rock,
  wetlands,
  mangrove,
  mediterranean_woodland,
  shrubland,
  cold_steppe,
  badlands,
  snowy_mountain,
  rocky_plateau,
  temperate_rainforest,
  salt_marsh,
  count_,
};

struct ColumnMetadata {
  Biome biome = Biome::plains;
  std::uint8_t feature_flags = 0;
};

// The tint the type's chunk meshes are drawn with (r2d's 0xRRGGBBAA).
[[nodiscard]] std::uint32_t tint_of(Block block);

// Solid for meshing/collision/raycast. Water is not solid (see-through,
// swimmable in a later life).
[[nodiscard]] bool is_solid(Block block);

// The GAME -> RENDER map, the one spell the mesher, the camera and the
// light all share: the 180-degree turn about the x axis (x, -y, -z) -
// a PROPER rotation (det +1), unlike the first build's y-only mirror
// whose det -1 mirrored the world (the "mouse x is flipped" field
// report: east landed on screen-left, so turning east read as turning
// left). Exposed for the frame's regression test.
[[nodiscard]] inline constexpr float game_to_render(
    float value, int axis /*0 = x, 1 = y, 2 = z*/) {
  return axis == 1 ? -value : (axis == 2 ? -value : value);
}

// --- chunks ------------------------------------------------------------------------

// Dimensions and x/z/y linear addressing live in chunk_layout.hpp. Keep this
// alias block as the orientation guide for the world-facing APIs.

// The SEED region: what the loader fills at startup. This is NOT the
// world's extent - the world is the set of loaded chunks and has none
// (block_at outside the loaded set reads air). These numbers survive only
// because the RGBA data-map is natively 256x256 and the current loader
// maps it one to one, so no source column is lost to resampling.
// T2.4 (sampler regions) and T2.8 (spawn and boundaries) retire them.
inline constexpr int kSeedChunksX = 16;
inline constexpr int kSeedChunksZ = 16;
inline constexpr int kSeedSizeX = kSeedChunksX * kChunkSizeX;
inline constexpr int kSeedSizeZ = kSeedChunksZ * kChunkSizeZ;

// In-chunk linear index: x fastest, then z, then y. Chunk-local by
// contract - every caller passes offsets from ws::world::block_of, which
// are inside [0, chunk_size) by construction (negative world coordinates
// belong to a NEGATIVE chunk at a positive local offset, which is why
// raw / and % must never be used to reach here).

// One loaded chunk. Storage is dense and contiguous INSIDE the chunk (the
// cell order above) while the WORLD is sparse between chunks: the
// directory (ws::world::ChunkDirectory<Chunk>, see World below) holds
// only what is loaded, so an unloaded column costs nothing.
//
// The per-column metadata that used to live in one fixed array over the
// whole world moves here too - it describes THIS chunk's columns, and it
// is unloaded with them.
struct Chunk {
  explicit Chunk(ws::world::ChunkCoord address) : coord(address) {
    blocks.resize(static_cast<std::size_t>(kBlocksPerColumn), Block::air);
  }

  static constexpr std::uint32_t kAllMeshSections =
      (1u << kVerticalSections) - 1u;

  ws::world::ChunkCoord coord{};
  ws::world::ChunkState state{};
  // Zero is the legacy/imported/no-generator identity. Production workers
  // stamp both values so persistence can distinguish algorithm and content
  // changes instead of silently regenerating a different world under a save.
  std::uint32_t generator_version = 0;
  std::uint32_t content_version = 0;
  // Unlike ChunkState::revision, this advances for EVERY actual cell edit,
  // including one made while kSave is already dirty. Persistence snapshots the
  // first counter and acknowledges only that exact revision in the second.
  // Neither value is serialized: a freshly loaded clean chunk starts at zero.
  std::uint64_t edit_revision = 0;
  std::uint64_t saved_revision = 0;
  std::vector<Block> blocks;
  // Mesh scheduling is section-granular even though loading/saving owns the
  // whole column. A dirty bit is cleared when its immutable snapshot starts;
  // an edit while that job runs sets it again and rejects the stale result.
  std::uint32_t mesh_dirty_sections = kAllMeshSections;
  std::uint32_t meshing_sections = 0;
  // kChunkSizeX * kChunkSizeZ entries, indexed x + z * kChunkSizeX.
  std::array<ColumnMetadata, static_cast<std::size_t>(kChunkSizeX) *
                                 kChunkSizeZ>
      columns{};
};

// The directory the world reads its chunks from. Generic (it knows
// nothing about blocks); the payload above is the game-specific half.
using ChunkStore = ws::world::ChunkDirectory<Chunk>;

// Immutable worker input: one section plus a one-cell halo on every axis.
// Vertical neighbors are real cells; only the world's Y=0/128 bounds read air.
template <int SizeY>
struct BasicChunkMeshSnapshot {
  static_assert(SizeY > 0);
  static constexpr int kSizeY = SizeY;
  static constexpr int kHaloSizeX = kChunkSizeX + 2;
  static constexpr int kHaloSizeY = SizeY + 2;
  static constexpr int kHaloSizeZ = kChunkSizeZ + 2;
  std::array<Block, static_cast<std::size_t>(kHaloSizeX) * kHaloSizeY *
                        kHaloSizeZ>
      blocks{};
  int cx = 0, cy = 0, cz = 0;
  std::uint64_t revision = 0;

  [[nodiscard]] static constexpr std::size_t index(
      int x, int y, int z) noexcept {
    return (static_cast<std::size_t>(y + 1) * kHaloSizeZ +
            static_cast<std::size_t>(z + 1)) *
               kHaloSizeX +
           static_cast<std::size_t>(x + 1);
  }

  [[nodiscard]] Block at(int x, int y, int z) const noexcept {
    if (x < -1 || x > kChunkSizeX || y < -1 || y > SizeY || z < -1 ||
        z > kChunkSizeZ) {
      return Block::air;
    }
    return blocks[index(x, y, z)];
  }
};

using ChunkMeshSnapshot = BasicChunkMeshSnapshot<kChunkSizeY>;

void mesh_chunk_snapshot(const ChunkMeshSnapshot& snapshot,
                         std::vector<CpuMeshData>& class_meshes);

template <int SizeY>
void mesh_chunk_snapshot_for(const BasicChunkMeshSnapshot<SizeY>& snapshot,
                             std::vector<CpuMeshData>& class_meshes);

// --- the world ---------------------------------------------------------------------

class World {
 public:
  // Legacy in-memory generator retained for headless logic tests and the
  // optional benchmark path. It is not the production world generator:
  // normal gameplay uses terrain_world_io + WorldSampler's RGBA v2 map.
  // Keep this compatibility path isolated from production terrain tuning.
  void generate(std::uint32_t seed);

  // One independently generated chunk for the streaming path. The worker
  // touches no World: terrain and any trees overlapping this chunk are pure
  // functions of (address, seed), and the cancellation token is polled
  // between columns and decoration passes. The result owns its cells until
  // the streamer adopts it on the owner thread.
  [[nodiscard]] static ws::core::Result<Chunk> generate_chunk(
      ws::world::ChunkCoord address, std::uint32_t seed,
      const ws::jobs::CancelToken& cancel = {});

  // Unloads every chunk: blocks and per-column metadata read as their
  // defaults again (air, plains/0), exactly as the old fixed volume's
  // reset read. Nothing is regenerated.
  void reset_empty();

  // --- the loaded set -----------------------------------------------------------
  // Reads never materialize a chunk: block_at/column_metadata of an
  // unloaded chunk answer air/defaults. Writes REFUSE an unloaded chunk
  // rather than conjuring one - whether a chunk should exist is the
  // loader's decision (the lifecycle state machine, T2.3), not an
  // incidental side effect of an edit.
  [[nodiscard]] const Chunk* find_chunk(int cx, int cz) const noexcept;
  [[nodiscard]] Chunk* find_chunk(int cx, int cz) noexcept;
  [[nodiscard]] bool has_chunk(int cx, int cz) const noexcept;

  // Loads the chunk (air-filled) when it is not loaded, and returns it.
  // The reference is stable across further loads, so a generator may
  // hold one while the directory keeps filling.
  Chunk& load_chunk(int cx, int cz);

  // Drops the chunk; false when it was not loaded. Unloading is how the
  // world hands memory back.
  bool unload_chunk(int cx, int cz) noexcept;

  [[nodiscard]] std::size_t chunk_count() const noexcept;
  [[nodiscard]] bool empty() const noexcept;

  // Every loaded chunk, in the directory's deterministic address order.
  // `visit` is called as (cx, cz).
  template <class Fn>
  void for_each_chunk(Fn&& visit) const {
    chunks_.for_each([&visit](const Chunk& chunk) {
      visit(chunk.coord.x, chunk.coord.z);
    });
  }

  [[nodiscard]] bool set_column_metadata(
      int x, int z, Biome biome, std::uint8_t feature_flags) noexcept;
  [[nodiscard]] ColumnMetadata column_metadata(int x, int z) const noexcept;


  // The block at game-space integer coordinates; outside the loaded set
  // reads air (the world floats in a void).
  [[nodiscard]] Block block_at(int x, int y, int z) const;

  // Sets one loaded chunk's block; true when the table changed. The caller
  // decides the mesh rebuild (the game rebuilds the touched chunk, and
  // a chunk-boundary block its neighbor's too).
  bool set_block(int x, int y, int z, Block block);

  // Build a renderer-independent CPU mesh snapshot for one section. The
  // two-argument compatibility overloads address the lower section (cy=0).
  [[nodiscard]] std::vector<ChunkMeshData> build_chunk_meshes(
      int cx, int cz) const;
  [[nodiscard]] std::vector<ChunkMeshData> build_chunk_meshes(
      int cx, int cy, int cz) const;

  [[nodiscard]] ChunkMeshSnapshot snapshot_chunk(
      int cx, int cz, std::uint64_t revision) const;
  [[nodiscard]] ChunkMeshSnapshot snapshot_chunk(
      int cx, int cy, int cz, std::uint64_t revision) const;
  // Reusable render-class output for synchronous builds and worker scratch.
  void build_chunk_meshes(int cx, int cz,
                          std::vector<CpuMeshData>& class_meshes) const;
  void build_chunk_meshes(int cx, int cy, int cz,
                          std::vector<CpuMeshData>& class_meshes) const;

  // Direct read-only access to contiguous storage. The three-argument form
  // returns one section; the compatibility form returns the whole column.
  // Empty for an unloaded column or an invalid section Y.
  [[nodiscard]] std::span<const Block> chunk_data(
      int cx, int cz) const noexcept;
  [[nodiscard]] std::span<const Block> chunk_data(
      int cx, int cy, int cz) const noexcept;

  // Optional finite horizontal world limits, with exclusive maxima. The
  // legacy/test world is unbounded by default; production installs its plan.
  struct HorizontalBounds {
    int min_x = 0;
    int min_z = 0;
    int max_x = 0;
    int max_z = 0;
  };
  void set_horizontal_bounds(
      std::optional<HorizontalBounds> bounds) noexcept {
    horizontal_bounds_ = bounds;
  }
  [[nodiscard]] const std::optional<HorizontalBounds>& horizontal_bounds()
      const noexcept { return horizontal_bounds_; }

  // A zero-copy collision view over loaded data. Unloaded horizontal cells,
  // cells below Y=0 and cells outside configured bounds are collision-solid;
  // the grid includes a one-chunk halo so VoxelGrid3D can query those cells.
  [[nodiscard]] ws::physics3d::VoxelGrid3D collision_grid() const noexcept;

  // The highest solid block's y at a column, -1 when none (the spawn
  // probe).
  [[nodiscard]] int surface_height(int x, int z) const;

  // Surface-membership helper: true when a solid cell has at least one
  // non-solid 6-neighbor. Kept for terrain diagnostics/tests; runtime
  // collision queries use collision_grid() and the full solid occupancy.
  [[nodiscard]] bool is_exposed(int x, int y, int z) const;

  // --- the DDA raycast ----------------------------------------------------------
  // Amanatides & Woo grid traversal in GAME space, from `origin` along
  // `direction` (normalized internally) up to max_distance. The first
  // SOLID block hit: its cell, the entry face's normal (the axis the
  // ray stepped through, negated - the face's outward direction), and
  // the distance. A miss reads hit = false. Place position = cell +
  // normal (the empty cell the hit face looks at).
  using RayHit = ws::physics3d::VoxelGrid3D::RayHit;
  [[nodiscard]] RayHit raycast(const float origin[3],
                               const float direction[3],
                               float max_distance) const;

 private:
  static bool solid_query(const void* context, int x, int y,
                          int z) noexcept;
  static bool visible_solid_query(const void* context, int x, int y,
                                  int z) noexcept;
  [[nodiscard]] ws::physics3d::VoxelGrid3D grid(bool collision) const noexcept;

  // The sparse world: only the chunks that are loaded.
  ChunkStore chunks_;
  std::optional<HorizontalBounds> horizontal_bounds_{};
};

}  // namespace voxel
