// Opt-in Release comparison for production-plan T2.5. This is a CPU/storage
// harness, not a target-GPU certification: upload is renderer-style staging,
// and frame percentiles are explicitly limited to CPU visibility submission.

#include "chunk_mesher.hpp"
#include "perf.hpp"
#include "terrain_mapping.hpp"
#include "terrain_world_profile.hpp"

#include <ws/math/frustum.hpp>
#include <ws/rgba_terrain_core/world_sampler.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <stdexcept>
#include <vector>

namespace {

using voxel::Block;
using voxel::CpuMeshData;
using voxel::SectionCoord;
using Clock = std::chrono::steady_clock;

constexpr int kHorizontalChunks = 4;
constexpr int kSourceWidth = kHorizontalChunks * 16;
constexpr int kSourceOrigin = -kSourceWidth / 2;
constexpr int kWorldHeight = 128;
constexpr std::uint32_t kSeed = 0xC0FFEEu;

struct SourceVolume {
  std::vector<Block> blocks;
  std::array<voxel::ColumnMetadata, kSourceWidth * kSourceWidth> columns{};
  float camera_eye_y = 50.0f;
  double sample_ms = 0.0;
  double reconstruction_ms = 0.0;
  double mapping_ms = 0.0;

  [[nodiscard]] Block at(int x, int y, int z) const noexcept {
    if (x < kSourceOrigin || x >= kSourceOrigin + kSourceWidth ||
        z < kSourceOrigin || z >= kSourceOrigin + kSourceWidth || y < 0 ||
        y >= kWorldHeight) {
      return Block::air;
    }
    const int lx = x - kSourceOrigin;
    const int lz = z - kSourceOrigin;
    return blocks[static_cast<std::size_t>(lx + lz * kSourceWidth +
                                          y * kSourceWidth * kSourceWidth)];
  }
};

struct Section {
  SectionCoord coord{};
  std::vector<Block> blocks;
};

struct Metrics {
  int size_y = 0;
  int sections = 0;
  std::uint64_t resident_bytes = 0;
  std::uint64_t vertices = 0;
  std::uint64_t indices = 0;
  std::uint64_t upload_bytes = 0;
  std::uint64_t draw_calls = 0;
  std::uint64_t visible_draw_calls = 0;
  double surface_area = 0.0;
  double generation_ms = 0.0;
  double mesh_ms = 0.0;
  double max_section_mesh_ms = 0.0;
  double upload_staging_ms = 0.0;
  voxel::perf::FrameTimeWindow::Percentiles visibility{};
};

[[nodiscard]] SourceVolume make_source() {
  SourceVolume source;
  ws::rgba_terrain_core::WorldSampler sampler(
      voxel::terrain_world_profile::make_production_plan(kSeed));
  auto settings = voxel::terrain_world_profile::settings();
  settings.volume_height = kWorldHeight;
  ws::rgba_terrain_core::WorldDataMapImages maps;
  const auto start = Clock::now();
  (void)sampler.generate_rgba_region(
      voxel::terrain_world_profile::plan_x(kSourceOrigin),
      voxel::terrain_world_profile::plan_z(kSourceOrigin), kSourceWidth,
      kSourceWidth, settings, nullptr, nullptr, &maps);
  source.sample_ms = voxel::perf::ms_since(start);

  const auto reconstruct_start = Clock::now();
  const auto volume = ws::rgba_terrain_core::generate_voxel_volume(maps, settings);
  source.reconstruction_ms = voxel::perf::ms_since(reconstruct_start);
  volume.validate();

  const auto mapping_start = Clock::now();
  source.blocks.resize(volume.voxels.size(), Block::air);
  int surface = 0;
  for (std::size_t z = 0; z < volume.depth; ++z) {
    for (std::size_t x = 0; x < volume.width; ++x) {
      const auto& first = volume.at(x, 0, z);
      voxel::Biome biome = voxel::Biome::plains;
      if (!voxel::terrain_mapping::map_biome(first.biome_id, biome)) {
        throw std::runtime_error("unsupported production biome");
      }
      source.columns[x + z * volume.width] = {biome, first.feature_flags};
      for (std::size_t y = 0; y < volume.height; ++y) {
        const auto& cell = volume.at(x, y, z);
        Block block = Block::air;
        if (!voxel::terrain_mapping::supported_density(cell) ||
            !voxel::terrain_mapping::map_voxel(cell, block)) {
          throw std::runtime_error("unsupported production voxel");
        }
        source.blocks[x + z * volume.width + y * volume.width * volume.depth] =
            block;
        if (x == static_cast<std::size_t>(-kSourceOrigin) &&
            z == static_cast<std::size_t>(-kSourceOrigin) &&
            voxel::is_solid(block)) {
          surface = std::max(surface, static_cast<int>(y));
        }
      }
    }
  }
  source.mapping_ms = voxel::perf::ms_since(mapping_start);
  source.camera_eye_y = static_cast<float>(surface) + 2.62f;
  return source;
}

[[nodiscard]] ws::math::culling::Frustum camera_frustum(float eye_y) {
  const float eye[3] = {0.5f, -eye_y, -0.5f};
  const float target[3] = {0.5f, -eye_y, 0.5f};
  const float up[3] = {0.0f, -1.0f, 0.0f};
  return ws::math::culling::extract_frustum(
      eye, target, up, 70.0f * 0.01745329251994329577f, 1920.0f / 1080.0f,
      0.03f, 260.0f);
}

void accumulate_area(const CpuMeshData& mesh, double& area) {
  for (std::size_t i = 0; i < mesh.indices.size(); i += 3) {
    const auto& a = mesh.vertices[mesh.indices[i]].pos;
    const auto& b = mesh.vertices[mesh.indices[i + 1]].pos;
    const auto& c = mesh.vertices[mesh.indices[i + 2]].pos;
    const float u[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
    const float v[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
    const float cross[3] = {u[1] * v[2] - u[2] * v[1],
                            u[2] * v[0] - u[0] * v[2],
                            u[0] * v[1] - u[1] * v[0]};
    area += 0.5 * std::sqrt(cross[0] * cross[0] + cross[1] * cross[1] +
                            cross[2] * cross[2]);
  }
}

template <int SizeY>
[[nodiscard]] Metrics run_layout(const SourceVolume& source) {
  static_assert(kWorldHeight % SizeY == 0);
  Metrics result;
  result.size_y = SizeY;
  constexpr int kVerticalSections = kWorldHeight / SizeY;
  std::vector<Section> sections;
  sections.reserve(kHorizontalChunks * kHorizontalChunks * kVerticalSections);

  const auto generation_start = Clock::now();
  for (int cz = 0; cz < kHorizontalChunks; ++cz) {
    for (int cy = 0; cy < kVerticalSections; ++cy) {
      for (int cx = 0; cx < kHorizontalChunks; ++cx) {
        Section section;
        section.coord = {cx + kSourceOrigin / 16, cy, cz + kSourceOrigin / 16};
        section.blocks.resize(16 * SizeY * 16, Block::air);
        for (int y = 0; y < SizeY; ++y) {
          for (int z = 0; z < 16; ++z) {
            for (int x = 0; x < 16; ++x) {
              section.blocks[static_cast<std::size_t>(
                  voxel::block_index_for<SizeY>(x, y, z))] =
                  source.at(section.coord.x * 16 + x, cy * SizeY + y,
                            section.coord.z * 16 + z);
            }
          }
        }
        sections.push_back(std::move(section));
      }
    }
  }
  result.generation_ms = voxel::perf::ms_since(generation_start);
  result.sections = static_cast<int>(sections.size());
  for (const auto& section : sections) {
    result.resident_bytes += sizeof(Section) +
                             section.blocks.capacity() * sizeof(Block);
  }
  result.resident_bytes += sizeof(source.columns);

  std::vector<CpuMeshData> meshes;
  std::vector<voxel::CpuMeshVertex> staging_vertices;
  std::vector<std::uint32_t> staging_indices;
  std::vector<std::uint8_t> nonempty(sections.size() * voxel::atlas::kTileCount,
                                     0);
  const auto frustum = camera_frustum(source.camera_eye_y);
  float staging_observer = 0.0f;

  for (std::size_t si = 0; si < sections.size(); ++si) {
    const Section& section = sections[si];
    voxel::BasicChunkMeshSnapshot<SizeY> snapshot{};
    snapshot.cx = section.coord.x;
    snapshot.cy = section.coord.y;
    snapshot.cz = section.coord.z;
    const auto mesh_start = Clock::now();
    for (int y = -1; y <= SizeY; ++y) {
      for (int z = -1; z <= 16; ++z) {
        for (int x = -1; x <= 16; ++x) {
          snapshot.blocks[snapshot.index(x, y, z)] =
              source.at(section.coord.x * 16 + x, section.coord.y * SizeY + y,
                        section.coord.z * 16 + z);
        }
      }
    }
    voxel::mesh_chunk_snapshot_for(snapshot, meshes);
    const double mesh_ms = voxel::perf::ms_since(mesh_start);
    result.mesh_ms += mesh_ms;
    result.max_section_mesh_ms = std::max(result.max_section_mesh_ms, mesh_ms);

    const float minimum[3] = {static_cast<float>(section.coord.x * 16),
                              -static_cast<float>((section.coord.y + 1) * SizeY),
                              -static_cast<float>((section.coord.z + 1) * 16)};
    const float maximum[3] = {static_cast<float>((section.coord.x + 1) * 16),
                              -static_cast<float>(section.coord.y * SizeY),
                              -static_cast<float>(section.coord.z * 16)};
    const bool visible = ws::math::culling::aabb_visible(frustum, minimum, maximum);
    const auto upload_start = Clock::now();
    for (std::size_t tile = 0; tile < meshes.size(); ++tile) {
      const auto& mesh = meshes[tile];
      if (mesh.vertices.empty()) continue;
      nonempty[si * voxel::atlas::kTileCount + tile] = 1;
      ++result.draw_calls;
      if (visible) ++result.visible_draw_calls;
      result.vertices += mesh.vertices.size();
      result.indices += mesh.indices.size();
      accumulate_area(mesh, result.surface_area);
      staging_vertices.assign(mesh.vertices.begin(), mesh.vertices.end());
      staging_indices.assign(mesh.indices.begin(), mesh.indices.end());
      result.upload_bytes += staging_vertices.size() * sizeof(staging_vertices[0]) +
                             staging_indices.size() * sizeof(staging_indices[0]);
      staging_observer += staging_vertices.back().pos[0] +
                          static_cast<float>(staging_indices.back());
    }
    result.upload_staging_ms += voxel::perf::ms_since(upload_start);
  }

  voxel::perf::FrameTimeWindow frame_costs;
  std::uint64_t submitted = 0;
  for (int frame = 0; frame < 240; ++frame) {
    const auto frame_start = Clock::now();
    for (std::size_t si = 0; si < sections.size(); ++si) {
      const auto& coord = sections[si].coord;
      const float minimum[3] = {static_cast<float>(coord.x * 16),
                                -static_cast<float>((coord.y + 1) * SizeY),
                                -static_cast<float>((coord.z + 1) * 16)};
      const float maximum[3] = {static_cast<float>((coord.x + 1) * 16),
                                -static_cast<float>(coord.y * SizeY),
                                -static_cast<float>(coord.z * 16)};
      if (!ws::math::culling::aabb_visible(frustum, minimum, maximum)) continue;
      for (std::size_t tile = 0; tile < voxel::atlas::kTileCount; ++tile) {
        submitted += nonempty[si * voxel::atlas::kTileCount + tile];
      }
    }
    frame_costs.add(voxel::perf::ms_since(frame_start));
  }
  result.visibility = frame_costs.percentiles();
  if (staging_observer == -1.0f || submitted == 0) {
    throw std::runtime_error("benchmark produced no observable work");
  }
  return result;
}

void print_metrics(int round, const Metrics& m) {
  static double reference_surface_area = -1.0;
  if (reference_surface_area < 0.0) {
    reference_surface_area = m.surface_area;
  } else if (std::abs(m.surface_area - reference_surface_area) > 0.001) {
    throw std::runtime_error("layouts produced different surface areas");
  }
  std::printf(
      "layout,round=%d,size=16x%dx16,sections=%d,resident_blocks=%d,"
      "resident_bytes=%llu,generation_ms=%.3f,mesh_ms=%.3f,"
      "max_section_mesh_ms=%.3f,upload_staging_ms=%.3f,upload_bytes=%llu,"
      "vertices=%llu,indices=%llu,draw_calls=%llu,visible_draw_calls=%llu,"
      "surface_area=%.3f,cpu_visibility_p50_ms=%.4f,"
      "cpu_visibility_p95_ms=%.4f,cpu_visibility_p99_ms=%.4f\n",
      round, m.size_y, m.sections, kSourceWidth * kSourceWidth * kWorldHeight,
      static_cast<unsigned long long>(m.resident_bytes), m.generation_ms,
      m.mesh_ms, m.max_section_mesh_ms, m.upload_staging_ms,
      static_cast<unsigned long long>(m.upload_bytes),
      static_cast<unsigned long long>(m.vertices),
      static_cast<unsigned long long>(m.indices),
      static_cast<unsigned long long>(m.draw_calls),
      static_cast<unsigned long long>(m.visible_draw_calls), m.surface_area,
      m.visibility.p50_ms, m.visibility.p95_ms, m.visibility.p99_ms);
  std::fflush(stdout);
}

}  // namespace

int main(int argc, char** argv) {
  try {
    const int rounds = argc > 1 ? std::max(1, std::atoi(argv[1])) : 4;
    const SourceVolume source = make_source();
    std::printf(
        "chunk-layout-config,configuration=Release,seed=%u,source=production,"
        "origin=%d,width=%d,height=%d,sample_ms=%.3f,reconstruction_ms=%.3f,"
        "mapping_ms=%.3f,camera_eye_y=%.3f,camera_fov=70,aspect=1920x1080\n",
        kSeed, kSourceOrigin, kSourceWidth, kWorldHeight, source.sample_ms,
        source.reconstruction_ms, source.mapping_ms, source.camera_eye_y);
    for (int round = 0; round < rounds; ++round) {
      // Rotate the order so one layout does not always inherit a cold cache.
      switch (round % 4) {
        case 0:
          print_metrics(round, run_layout<16>(source));
          print_metrics(round, run_layout<32>(source));
          print_metrics(round, run_layout<64>(source));
          print_metrics(round, run_layout<128>(source));
          break;
        case 1:
          print_metrics(round, run_layout<32>(source));
          print_metrics(round, run_layout<64>(source));
          print_metrics(round, run_layout<128>(source));
          print_metrics(round, run_layout<16>(source));
          break;
        case 2:
          print_metrics(round, run_layout<64>(source));
          print_metrics(round, run_layout<128>(source));
          print_metrics(round, run_layout<16>(source));
          print_metrics(round, run_layout<32>(source));
          break;
        default:
          print_metrics(round, run_layout<128>(source));
          print_metrics(round, run_layout<16>(source));
          print_metrics(round, run_layout<32>(source));
          print_metrics(round, run_layout<64>(source));
          break;
      }
    }
    return 0;
  } catch (const std::exception& exception) {
    std::fprintf(stderr, "chunk layout benchmark failed: %s\n", exception.what());
    return 1;
  }
}
