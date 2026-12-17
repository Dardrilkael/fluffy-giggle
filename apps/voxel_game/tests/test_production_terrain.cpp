// T2.4: typed production regions are independent, pure chunk Results.

#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <map>
#include <memory>
#include <limits>
#include <random>
#include <string_view>
#include <thread>
#include <utility>

#include <doctest/doctest.h>

#include <ws/jobs/errors.hpp>

#include "chunk_streamer.hpp"
#include "production_terrain.hpp"
#include "production_spawn.hpp"
#include "terrain_mapping.hpp"

namespace {

using voxel::Block;
using voxel::Chunk;
using voxel::ChunkStreamer;
using voxel::ProductionTerrainGenerator;
using voxel::World;
using ws::rgba_terrain_core::VoxelVolume;
using ws::rgba_terrain_core::WorldSampler;
using ws::world::ChunkCoord;

std::shared_ptr<const WorldSampler> production_sampler() {
  // The whole-plan hydrology cost is paid once for the complete test binary.
  static const auto sampler = voxel::make_production_sampler(0xC0FFEEu);
  return sampler;
}

template <class Predicate>
bool pump_until(ChunkStreamer& streamer, World& world, float x, float z,
                Predicate predicate) {
  const auto deadline = std::chrono::steady_clock::now() +
                        std::chrono::seconds(120);
  while (std::chrono::steady_clock::now() < deadline) {
    streamer.update(world, x, z);
    if (predicate()) return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  streamer.update(world, x, z);
  return predicate();
}

void check_against_volume(const Chunk& chunk, const VoxelVolume& volume,
                          int local_origin_x, int local_origin_z,
                          bool include_water) {
  REQUIRE(volume.width >= static_cast<std::size_t>(local_origin_x +
                                                   voxel::kChunkSizeX));
  REQUIRE(volume.depth >= static_cast<std::size_t>(local_origin_z +
                                                   voxel::kChunkSizeZ));
  for (int z = 0; z < voxel::kChunkSizeZ; ++z) {
    for (int x = 0; x < voxel::kChunkSizeX; ++x) {
      const auto& first = volume.at(static_cast<std::size_t>(x + local_origin_x),
                                    0,
                                    static_cast<std::size_t>(z + local_origin_z));
      voxel::Biome biome = voxel::Biome::plains;
      REQUIRE(voxel::terrain_mapping::map_biome(first.biome_id, biome));
      const auto& column = chunk.columns[static_cast<std::size_t>(
          x + z * voxel::kChunkSizeX)];
      CHECK(column.biome == biome);
      CHECK(column.feature_flags == first.feature_flags);
      for (int y = 0; y < voxel::kWorldHeight; ++y) {
        const auto& source = volume.at(
            static_cast<std::size_t>(x + local_origin_x),
            static_cast<std::size_t>(y),
            static_cast<std::size_t>(z + local_origin_z));
        Block expected = Block::air;
        REQUIRE(voxel::terrain_mapping::map_voxel(source, expected));
        if (!include_water && expected == Block::water) expected = Block::air;
        CHECK(chunk.blocks[static_cast<std::size_t>(
                  voxel::column_block_index(x, y, z))] == expected);
      }
    }
  }
}

Block cell(const Chunk& chunk, int x, int y, int z) {
  return chunk.blocks[static_cast<std::size_t>(
      voxel::column_block_index(x, y, z))];
}

void check_same_content(const Chunk& a, const Chunk& b) {
  CHECK(a.coord == b.coord);
  CHECK(a.generator_version == b.generator_version);
  CHECK(a.content_version == b.content_version);
  CHECK(a.blocks == b.blocks);
  CHECK(a.mesh_dirty_sections == b.mesh_dirty_sections);
  CHECK(a.meshing_sections == b.meshing_sections);
  for (std::size_t i = 0; i < a.columns.size(); ++i) {
    CHECK(a.columns[i].biome == b.columns[i].biome);
    CHECK(a.columns[i].feature_flags == b.columns[i].feature_flags);
  }
}

void check_same_payload(const Chunk& a, const Chunk& b) {
  check_same_content(a, b);
  CHECK(a.state.revision == b.state.revision);
  CHECK(a.state.dirty == b.state.dirty);
  CHECK(a.state.lifecycle == b.state.lifecycle);
}

using ChunkMap = std::map<ChunkCoord, Chunk, ws::world::ChunkAddressLess>;

[[nodiscard]] std::vector<ChunkCoord> determinism_area() {
  std::vector<ChunkCoord> addresses;
  addresses.reserve(25);
  for (int z = -2; z <= 2; ++z) {
    for (int x = -2; x <= 2; ++x) addresses.push_back({x, z});
  }
  return addresses;
}

// Workers only return owned Results. The drain thread integrates in actual
// completion order into an ordered address map; completion order never becomes
// iteration or feature order. Alternate requests use a real copied sampler,
// whose immutable hydrology cache is shared with the original.
[[nodiscard]] bool generate_in_completion_order(
    const ProductionTerrainGenerator& original,
    const ProductionTerrainGenerator& copied, ws::jobs::JobSystem& jobs,
    const std::vector<ChunkCoord>& request_order, ChunkMap& generated) {
  generated.clear();
  std::size_t failures = 0;
  std::size_t completions = 0;
  for (std::size_t i = 0; i < request_order.size(); ++i) {
    const ChunkCoord address = request_order[i];
    ws::jobs::JobCallbacks<Chunk> callbacks;
    callbacks.on_complete = [&](ws::jobs::JobHandle<Chunk> handle) {
      auto result = handle.take();
      ++completions;
      if (!result) {
        ++failures;
        return;
      }
      generated.emplace(result->coord, std::move(*result));
    };
    const bool use_copy = (i & 1u) != 0u;
    (void)jobs.submit<Chunk>(
        [&, address, use_copy](ws::jobs::JobContext& context) {
          const auto& generator = use_copy ? copied : original;
          return generator.generate(address, context.token());
        }, ws::jobs::Priority::normal, {}, std::move(callbacks));
  }
  jobs.wait_all();
  const auto deadline = std::chrono::steady_clock::now() +
                        std::chrono::seconds(120);
  while (completions < request_order.size() &&
         std::chrono::steady_clock::now() < deadline) {
    (void)jobs.drain();
    std::this_thread::yield();
  }
  (void)jobs.drain();
  return failures == 0 && completions == request_order.size() &&
         generated.size() == request_order.size();
}

}  // namespace

TEST_CASE("production staged chunks preserve canonical terrain and feature seams") {
  const auto sampler = production_sampler();
  const ProductionTerrainGenerator generator{sampler};
  const auto settings = voxel::terrain_world_profile::settings();
  ws::rgba_terrain_core::WorldDataMapImages maps;
  const auto prewarm_start = std::chrono::steady_clock::now();
  constexpr int halo = voxel::production_content::kFeatureHalo;
  (void)sampler->generate_rgba_region(
      voxel::terrain_world_profile::plan_x(-16 - halo),
      voxel::terrain_world_profile::plan_z(-16 - halo),
      32 + 2 * halo, 32 + 2 * halo, settings, nullptr, nullptr, &maps);
  const auto canonical = ws::rgba_terrain_core::generate_voxel_volume(
      maps, settings);
  const auto prewarm_ms = std::chrono::duration<double, std::milli>(
      std::chrono::steady_clock::now() - prewarm_start).count();
  MESSAGE("production ", 32 + 2 * halo, "x", 32 + 2 * halo,
          " cold region + hydrology pre-warm: ", prewarm_ms, " ms");
  const auto chunks_start = std::chrono::steady_clock::now();

  for (const ChunkCoord address : std::array<ChunkCoord, 4>{{
           ChunkCoord{-1, -1}, ChunkCoord{0, -1},
           ChunkCoord{-1, 0}, ChunkCoord{0, 0}}}) {
    auto generated = generator.generate_to(
        address, voxel::ProductionPass::biome_surface);
    REQUIRE(generated.has_value());
    CHECK(generated->coord == address);
    CHECK(generated->generator_version ==
          voxel::terrain_world_profile::kLegacyGeneratorVersion);
    CHECK(generated->content_version ==
          voxel::terrain_world_profile::kContentVersion);
    CHECK(generated->state.lifecycle == ws::world::ChunkLifecycle::kGenerating);
    CHECK(generated->state.dirty == ws::world::DirtyFlag::kNone);
    check_against_volume(*generated, canonical,
                         (address.x + 1) * 16 + halo,
                         (address.z + 1) * 16 + halo, false);
  }
  const auto chunks_ms = std::chrono::duration<double, std::milli>(
      std::chrono::steady_clock::now() - chunks_start).count();
  MESSAGE("four warm staged chunks + byte comparisons: ", chunks_ms,
          " ms; average ", chunks_ms / 4.0, " ms");
  // Pass contracts and feature seams share this process's hydrology pre-warm.
  // CTest discovers doctest cases as separate processes, so keep the heavy
  // production fixtures in this one acceptance case rather than re-eroding the
  // same finite plan for every assertion group.
  int cave_removals = 0;
  int ore_additions = 0;
  int decoration_additions = 0;
  int fluid_additions = 0;

  for (int cz = -1; cz <= 1; ++cz) {
    for (int cx = -1; cx <= 1; ++cx) {
      const ChunkCoord address{cx, cz};
      auto sampled = generator.generate_to(
          address, voxel::ProductionPass::sampled_terrain);
      auto surface = generator.generate_to(
          address, voxel::ProductionPass::biome_surface);
      auto caves = generator.generate_to(address, voxel::ProductionPass::caves);
      auto ores = generator.generate_to(address, voxel::ProductionPass::ores);
      auto decorated = generator.generate_to(
          address, voxel::ProductionPass::decorations);
      auto full = generator.generate(address);
      REQUIRE(sampled.has_value());
      REQUIRE(surface.has_value());
      REQUIRE(caves.has_value());
      REQUIRE(ores.has_value());
      REQUIRE(decorated.has_value());
      REQUIRE(full.has_value());
      for (const Chunk* chunk : {&*sampled, &*surface, &*caves, &*ores,
                                 &*decorated, &*full}) {
        CHECK(chunk->state.dirty == ws::world::DirtyFlag::kNone);
        CHECK(chunk->state.revision == 0);
        CHECK(chunk->generator_version == 2);
        CHECK(chunk->content_version == 1);
      }

      for (int z = 0; z < voxel::kChunkSizeZ; ++z) {
        for (int x = 0; x < voxel::kChunkSizeX; ++x) {
          for (int y = 0; y < voxel::kWorldHeight; ++y) {
            const Block terrain = cell(*sampled, x, y, z);
            const Block surfaced = cell(*surface, x, y, z);
            const Block carved = cell(*caves, x, y, z);
            const Block mineral = cell(*ores, x, y, z);
            const Block feature = cell(*decorated, x, y, z);
            const Block fluid = cell(*full, x, y, z);
            CHECK(terrain != Block::water);
            if (terrain != Block::air) CHECK(terrain == Block::stone);
            if (surfaced != terrain) {
              CHECK(terrain == Block::stone);
              CHECK(surfaced != Block::air);
              CHECK(surfaced != Block::water);
            }
            if (carved != surfaced) {
              CHECK(surfaced != Block::air);
              CHECK(carved == Block::air);
              ++cave_removals;
            }
            if (mineral != carved) {
              CHECK(carved == Block::stone);
              CHECK((mineral == Block::coal_ore ||
                     mineral == Block::iron_ore));
              ++ore_additions;
            }
            if (feature != mineral) {
              CHECK(mineral == Block::air);
              CHECK(feature != Block::air);
              CHECK(feature != Block::water);
              ++decoration_additions;
            }
            if (fluid != feature) {
              CHECK(feature == Block::air);
              CHECK(fluid == Block::water);
              ++fluid_additions;
            }
          }
        }
      }
    }
  }
  // The immediate spawn area is dry. Probe outward only until a wet chunk
  // proves the final air->water transition instead of running all six passes
  // over the whole search area.
  for (int radius = 2; radius <= 4 && fluid_additions == 0; ++radius) {
    for (int cz = -radius; cz <= radius && fluid_additions == 0; ++cz) {
      for (int cx = -radius; cx <= radius && fluid_additions == 0; ++cx) {
        if (std::max(std::abs(cx), std::abs(cz)) != radius) continue;
        auto decorated = generator.generate_to(
            ChunkCoord{cx, cz}, voxel::ProductionPass::decorations);
        auto full = generator.generate(ChunkCoord{cx, cz});
        REQUIRE(decorated.has_value());
        REQUIRE(full.has_value());
        for (int z = 0; z < voxel::kChunkSizeZ; ++z) {
          for (int x = 0; x < voxel::kChunkSizeX; ++x) {
            for (int y = 0; y < voxel::kWorldHeight; ++y) {
              const Block feature = cell(*decorated, x, y, z);
              const Block fluid = cell(*full, x, y, z);
              if (feature == fluid) continue;
              CHECK(feature == Block::air);
              CHECK(fluid == Block::water);
              ++fluid_additions;
            }
          }
        }
      }
    }
  }
  MESSAGE("pass effects: caves=", cave_removals, " ores=", ore_additions,
          " decorations=", decoration_additions, " fluids=", fluid_additions);
  CHECK(cave_removals > 0);
  CHECK(ore_additions > 0);
  CHECK(decoration_additions > 0);
  CHECK(fluid_additions > 0);

  using voxel::ProductionFeatureSite;
  using voxel::production_content::DecorationKind;
  bool west = false, east = false, north = false, south = false;
  bool northwest = false, northeast = false;
  bool southwest = false, southeast = false;
  bool ruin_geometry = false, village_geometry = false;
  std::array<int, 3> kind_counts{};
  std::array<int, 4> diagonal_queries{};
  std::map<std::pair<int, int>, std::vector<ProductionFeatureSite>> site_sets;
  int generated_feature_chunks = 0;
  const auto complete = [&] {
    return west && east && north && south && northwest && northeast &&
           southwest && southeast && ruin_geometry && village_geometry;
  };

  // Query a bounded signed area, but generate only chunks that supply a new
  // acceptance case. The default seed finds every case inside this bound.
  for (int cz = -20; cz <= 20 && !complete(); ++cz) {
    for (int cx = -20; cx <= 20 && !complete(); ++cx) {
      const ChunkCoord address{cx, cz};
      auto sites = generator.feature_sites(address);
      REQUIRE(sites.has_value());
      CHECK(std::is_sorted(sites->begin(), sites->end(),
                           [](const auto& a, const auto& b) {
        if (a.z != b.z) return a.z < b.z;
        if (a.x != b.x) return a.x < b.x;
        return a.rule_index < b.rule_index;
      }));
      const int origin_x = cx * voxel::kChunkSizeX;
      const int origin_z = cz * voxel::kChunkSizeZ;
      bool needed = false;
      for (const ProductionFeatureSite& site : *sites) {
        ++kind_counts[static_cast<std::size_t>(site.kind)];
        const int local_anchor_x = site.x - origin_x;
        const int local_anchor_z = site.z - origin_z;
        if (local_anchor_x >= 0 && local_anchor_x < voxel::kChunkSizeX &&
            local_anchor_z >= 0 && local_anchor_z < voxel::kChunkSizeZ &&
            ((site.kind == DecorationKind::ruin && !ruin_geometry) ||
             (site.kind == DecorationKind::village && !village_geometry))) {
          needed = true;
        }
        if (site.kind != DecorationKind::tree) continue;
        const int anchor_chunk_x = ws::world::floor_div(
            site.x, voxel::kChunkSizeX);
        const int anchor_chunk_z = ws::world::floor_div(
            site.z, voxel::kChunkSizeZ);
        const bool from_west = anchor_chunk_x < cx;
        const bool from_east = anchor_chunk_x > cx;
        const bool from_north = anchor_chunk_z < cz;
        const bool from_south = anchor_chunk_z > cz;
        if (anchor_chunk_x != cx && anchor_chunk_z != cz) {
          const int diagonal = (from_east ? 1 : 0) + (from_south ? 2 : 0);
          ++diagonal_queries[static_cast<std::size_t>(diagonal)];
        }
        needed = needed || (from_west && !west) || (from_east && !east) ||
                 (from_north && !north) || (from_south && !south) ||
                 (from_west && from_north && !northwest) ||
                 (from_east && from_north && !northeast) ||
                 (from_west && from_south && !southwest) ||
                 (from_east && from_south && !southeast);
      }

      if (needed) {
        auto decorated = generator.generate_to(
            address, voxel::ProductionPass::decorations);
        REQUIRE(decorated.has_value());
        ++generated_feature_chunks;
        for (const ProductionFeatureSite& site : *sites) {
          const int local_anchor_x = site.x - origin_x;
          const int local_anchor_z = site.z - origin_z;
          if (local_anchor_x >= 0 && local_anchor_x < voxel::kChunkSizeX &&
              local_anchor_z >= 0 && local_anchor_z < voxel::kChunkSizeZ &&
              cell(*decorated, local_anchor_x, site.y + 1, local_anchor_z) ==
                  Block::cobblestone) {
            ruin_geometry = ruin_geometry ||
                            site.kind == DecorationKind::ruin;
            village_geometry = village_geometry ||
                               site.kind == DecorationKind::village;
          }
          if (site.kind != DecorationKind::tree) continue;
          const int anchor_chunk_x = ws::world::floor_div(
              site.x, voxel::kChunkSizeX);
          const int anchor_chunk_z = ws::world::floor_div(
              site.z, voxel::kChunkSizeZ);
          for (int dz = -2; dz <= 2; ++dz) {
            for (int dx = -2; dx <= 2; ++dx) {
              const int local_x = site.x + dx - origin_x;
              const int local_z = site.z + dz - origin_z;
              if (local_x < 0 || local_x >= voxel::kChunkSizeX ||
                  local_z < 0 || local_z >= voxel::kChunkSizeZ ||
                  cell(*decorated, local_x, site.y + 3, local_z) !=
                      Block::leaves) {
                continue;
              }
              const bool from_west = anchor_chunk_x < cx;
              const bool from_east = anchor_chunk_x > cx;
              const bool from_north = anchor_chunk_z < cz;
              const bool from_south = anchor_chunk_z > cz;
              west = west || from_west;
              east = east || from_east;
              north = north || from_north;
              south = south || from_south;
              northwest = northwest || (from_west && from_north);
              northeast = northeast || (from_east && from_north);
              southwest = southwest || (from_west && from_south);
              southeast = southeast || (from_east && from_south);
            }
          }
        }
      }

      // Every already queried neighbor must independently reproduce a site
      // whose horizontal footprint crosses their shared edge or corner.
      const auto check_shared = [](const auto& source, const auto& other,
                                   int other_cx, int other_cz) {
        const int other_x = other_cx * voxel::kChunkSizeX;
        const int other_z = other_cz * voxel::kChunkSizeZ;
        for (const ProductionFeatureSite& site : source) {
          const auto& rule = voxel::production_content::kDecorationRules[
              site.rule_index];
          const int halo = rule.horizontal_radius;
          if (site.x + halo < other_x ||
              site.x - halo >= other_x + voxel::kChunkSizeX ||
              site.z + halo < other_z ||
              site.z - halo >= other_z + voxel::kChunkSizeZ) {
            continue;
          }
          CHECK(std::find(other.begin(), other.end(), site) != other.end());
        }
      };
      site_sets.emplace(std::pair<int, int>{cx, cz}, *sites);
      for (const auto& neighbor_key : {std::pair<int, int>{cx - 1, cz},
                                       std::pair<int, int>{cx, cz - 1}}) {
        const auto neighbor = site_sets.find(neighbor_key);
        if (neighbor == site_sets.end()) continue;
        check_shared(*sites, neighbor->second, neighbor_key.first,
                     neighbor_key.second);
        check_shared(neighbor->second, *sites, cx, cz);
      }
    }
  }

  MESSAGE("feature query counts (tree/ruin/village, including halos): ",
          kind_counts[0], "/", kind_counts[1], "/", kind_counts[2],
          " diagonal queries NW/NE/SW/SE: ", diagonal_queries[0], "/",
          diagonal_queries[1], "/", diagonal_queries[2], "/",
          diagonal_queries[3], " queried=", site_sets.size(),
          " generated=", generated_feature_chunks);
  CHECK(kind_counts[0] > 0);
  CHECK(kind_counts[1] > 0);
  CHECK(kind_counts[2] > 0);
  CHECK(ruin_geometry);
  CHECK(village_geometry);
  CHECK(west);
  CHECK(east);
  CHECK(north);
  CHECK(south);
  CHECK(northwest);
  CHECK(northeast);
  CHECK(southwest);
  CHECK(southeast);

  // Forward and reverse request orders produce byte-identical owned payloads.
  std::array<Chunk, 4> forward{
      Chunk{ChunkCoord{-1, -1}}, Chunk{ChunkCoord{0, -1}},
      Chunk{ChunkCoord{-1, 0}}, Chunk{ChunkCoord{0, 0}}};
  for (Chunk& chunk : forward) {
    auto generated = generator.generate(chunk.coord);
    REQUIRE(generated.has_value());
    chunk = std::move(*generated);
  }
  for (auto it = forward.rbegin(); it != forward.rend(); ++it) {
    auto generated = generator.generate(it->coord);
    REQUIRE(generated.has_value());
    check_same_payload(*it, *generated);
  }
}

TEST_CASE("production generation is byte-identical across request and worker orders") {
  constexpr std::uint32_t seed = 0xC0FFEEu;
  const auto sampler = production_sampler();
  const ProductionTerrainGenerator generator{sampler};
  const auto addresses = determinism_area();
  ChunkMap canonical;

  // The first canonical request pays cold hydrology; all later orders compare
  // against the exact owner-independent payload, including structure blocks.
  for (const ChunkCoord address : addresses) {
    auto generated = generator.generate(address);
    REQUIRE(generated.has_value());
    canonical.emplace(address, std::move(*generated));
  }
  REQUIRE(canonical.size() == addresses.size());

  // A distinct sampler pays its own explicit pre-warm before generating any
  // result chunks. Its warm output must equal the cold-then-warm canonical run.
  auto independent = voxel::make_production_sampler(seed);
  ws::rgba_terrain_core::WorldDataMapImages warmup;
  (void)independent->generate_rgba_region(
      voxel::terrain_world_profile::plan_x(0),
      voxel::terrain_world_profile::plan_z(0), 1, 1,
      voxel::terrain_world_profile::settings(), nullptr, nullptr, &warmup);
  const ProductionTerrainGenerator prewarmed{independent};
  for (const auto& [address, expected] : canonical) {
    INFO("prewarmed chunk ", address.x, ",", address.z);
    auto generated = prewarmed.generate(address);
    REQUIRE(generated.has_value());
    check_same_payload(expected, *generated);
  }

  auto copied_sampler = std::make_shared<const WorldSampler>(*sampler);
  const ProductionTerrainGenerator copied{copied_sampler};
  for (const auto& [address, expected] : canonical) {
    INFO("copied sampler chunk ", address.x, ",", address.z);
    auto original_sites = generator.feature_sites(address);
    auto copied_sites = copied.feature_sites(address);
    REQUIRE(original_sites.has_value());
    REQUIRE(copied_sites.has_value());
    CHECK(*original_sites == *copied_sites);
    auto generated = copied.generate(address);
    REQUIRE(generated.has_value());
    check_same_payload(expected, *generated);
  }

  // Full cross product: 20 deterministic shuffles at each of 1, 2, 4 and the
  // default worker count = 2,000 concurrently requested production chunks.
  for (const unsigned worker_count : std::array<unsigned, 4>{{1, 2, 4, 0}}) {
    ws::jobs::JobSystem jobs{worker_count};
    if (worker_count == 0) {
      CHECK(jobs.thread_count() > 0);
    } else {
      CHECK(jobs.thread_count() == worker_count);
    }
    for (int order_index = 0; order_index < 20; ++order_index) {
      auto request_order = addresses;
      std::mt19937 random(0xD37E12u +
                          static_cast<std::uint32_t>(order_index));
      std::shuffle(request_order.begin(), request_order.end(), random);
      ChunkMap generated;
      INFO("workers=", worker_count, " order=", order_index);
      REQUIRE(generate_in_completion_order(generator, copied, jobs,
                                           request_order, generated));
      for (const auto& [address, expected] : canonical) {
        INFO("workers=", worker_count, " order=", order_index,
             " chunk=", address.x, ",", address.z);
        const auto actual = generated.find(address);
        REQUIRE(actual != generated.end());
        check_same_payload(expected, actual->second);
      }
    }
  }

  // A cancelled request leaves no poisoned chunk or sampler state. Retrying
  // the same address with the cleared token restores the canonical bytes.
  auto retry_flag = std::make_shared<std::atomic<bool>>(true);
  const ws::jobs::CancelToken retry_cancel{retry_flag};
  auto cancelled = generator.generate(ChunkCoord{0, 0}, retry_cancel);
  REQUIRE_FALSE(cancelled.has_value());
  CHECK(cancelled.error().code ==
        static_cast<std::int32_t>(ws::jobs::JobError::cancelled));
  retry_flag->store(false);
  auto retried = generator.generate(ChunkCoord{0, 0}, retry_cancel);
  REQUIRE(retried.has_value());
  check_same_payload(canonical.at(ChunkCoord{0, 0}), *retried);

  // Exercise actual owner-thread World eviction/reload, not just a discarded
  // local vector. Streaming legitimately changes lifecycle/revision/dirty
  // state, so regenerated content is compared separately from owner state.
  ws::jobs::JobSystem stream_jobs{4};
  ChunkStreamer::Config config;
  config.view_radius = 2;
  config.keep_radius = 2;
  config.max_requests_per_update = 25;
  config.max_completions_per_update = 25;
  config.max_unloads_per_update = 25;
  config.max_in_flight = 25;
  ChunkStreamer streamer{
      stream_jobs,
      [generator](ChunkCoord address, const ws::jobs::CancelToken& cancel) {
        return generator.generate(address, cancel);
      }, config};
  streamer.reset_generator(
      [generator](ChunkCoord address, const ws::jobs::CancelToken& cancel) {
        return generator.generate(address, cancel);
      }, voxel::production_plan_contains);
  World world;
  REQUIRE(pump_until(streamer, world, 0.0f, 0.0f,
                     [&] { return world.chunk_count() == addresses.size(); }));
  const auto canonical_absent = [&] {
    for (const auto& [address, expected] : canonical) {
      (void)expected;
      if (world.has_chunk(address.x, address.z)) return false;
    }
    return true;
  };
  REQUIRE(pump_until(streamer, world, 1600.0f, 0.0f, canonical_absent));
  CHECK(streamer.stats().unloads >= addresses.size());
  const auto canonical_reloaded = [&] {
    for (const auto& [address, expected] : canonical) {
      (void)expected;
      if (!world.has_chunk(address.x, address.z)) return false;
    }
    return true;
  };
  REQUIRE(pump_until(streamer, world, 0.0f, 0.0f, canonical_reloaded));
  CHECK(streamer.stats().failures == 0);
  for (const auto& [address, expected] : canonical) {
    INFO("reloaded chunk ", address.x, ",", address.z);
    const Chunk* actual = world.find_chunk(address.x, address.z);
    REQUIRE(actual != nullptr);
    check_same_content(expected, *actual);
    CHECK(actual->state.dirty == ws::world::DirtyFlag::kMesh);
    CHECK(actual->state.lifecycle == ws::world::ChunkLifecycle::kDirty);
  }
}

TEST_CASE("production generation rejects cancellation and the finite boundary") {
  const ProductionTerrainGenerator generator{production_sampler()};
  CHECK(voxel::production_plan_contains(ChunkCoord{-128, -128}));
  CHECK(voxel::production_plan_contains(ChunkCoord{127, 127}));
  CHECK_FALSE(voxel::production_plan_contains(ChunkCoord{-129, 0}));
  CHECK_FALSE(voxel::production_plan_contains(ChunkCoord{128, 0}));
  CHECK_FALSE(voxel::production_plan_contains(ChunkCoord{0, -129}));
  CHECK_FALSE(voxel::production_plan_contains(ChunkCoord{0, 128}));

  auto outside = generator.generate(ChunkCoord{128, 0});
  REQUIRE_FALSE(outside.has_value());
  CHECK(std::string_view{outside.error().category} == "voxel.production_terrain");
  CHECK(outside.error().code == 1);

  auto flag = std::make_shared<std::atomic<bool>>(true);
  const ws::jobs::CancelToken cancel{flag};
  auto cancelled = generator.generate(ChunkCoord{0, 0}, cancel);
  REQUIRE_FALSE(cancelled.has_value());
  CHECK(cancelled.error().code ==
        static_cast<std::int32_t>(ws::jobs::JobError::cancelled));
}

TEST_CASE("production generation does not read or materialize a World") {
  World world;
  (void)world.load_chunk(0, 0);
  REQUIRE(world.set_block(0, 4, 0, Block::bricks));
  const ProductionTerrainGenerator generator{production_sampler()};
  auto generated = generator.generate(ChunkCoord{0, 0});
  REQUIRE(generated.has_value());
  CHECK(world.chunk_count() == 1);
  CHECK(world.block_at(0, 4, 0) == Block::bricks);
}

TEST_CASE("production streaming crosses the old 256-square in either completion order") {
  ws::jobs::JobSystem jobs{2};
  const ProductionTerrainGenerator generator{production_sampler()};
  ChunkStreamer::Config config;
  config.view_radius = 0;
  config.keep_radius = 0;
  config.max_requests_per_update = 1;
  config.max_completions_per_update = 1;
  config.max_in_flight = 1;
  ChunkStreamer streamer{
      jobs,
      [generator](ChunkCoord address, const ws::jobs::CancelToken& cancel) {
        return generator.generate(address, cancel);
      },
      config};
  streamer.reset_generator(
      [generator](ChunkCoord address, const ws::jobs::CancelToken& cancel) {
        return generator.generate(address, cancel);
      },
      voxel::production_plan_contains);
  World world;

  // X=256 and Z=-256 are both outside the retired 0..255 PNG footprint.
  const bool crossed = pump_until(streamer, world, 256.0f, 16.0f,
                                  [&] { return world.has_chunk(16, 1); });
  const auto stats = streamer.stats();
  INFO("requests=", stats.requests, " completions=", stats.completions,
       " failures=", stats.failures, " cancellations=", stats.cancellations,
       " discards=", stats.discards, " unloads=", stats.unloads,
       " in_flight=", stats.in_flight);
  REQUIRE(crossed);
  REQUIRE(pump_until(streamer, world, -256.0f, -16.0f,
                     [&] { return world.has_chunk(-16, -1); }));
  CHECK(world.block_at(256, 0, 16) != Block::count_);
  CHECK(streamer.stats().completions == 2);
}

TEST_CASE("terminal results outside current admission are discarded once") {
  ws::jobs::JobSystem jobs{1};
  std::atomic<bool> admitted{true};
  ChunkStreamer::Config config;
  config.view_radius = 0;
  config.keep_radius = 0;
  config.max_requests_per_update = 1;
  config.max_completions_per_update = 1;
  config.max_in_flight = 1;
  const ChunkStreamer::Generator generator =
      [](ChunkCoord, const ws::jobs::CancelToken&) -> ws::core::Result<Chunk> {
    return ws::core::fail(1, "test.outside", "outside current plan");
  };
  ChunkStreamer streamer{jobs, generator, config};
  streamer.reset_generator(generator, [&admitted](ChunkCoord) {
    return admitted.load();
  });
  World world;
  streamer.update(world, 0.0f, 0.0f);
  REQUIRE(streamer.stats().requests == 1);
  admitted = false;
  REQUIRE(pump_until(streamer, world, 0.0f, 0.0f,
                     [&] { return streamer.stats().discards == 1; }));
  for (int i = 0; i < 8; ++i) streamer.update(world, 0.0f, 0.0f);
  CHECK(world.chunk_count() == 0);
  CHECK(streamer.stats().requests == 1);
  CHECK(streamer.stats().discards == 1);
  CHECK(streamer.stats().failures == 0);
}

TEST_CASE("streamer finite admission never submits out-of-plan jobs") {
  ws::jobs::JobSystem jobs{1};
  ChunkStreamer::Config config;
  config.view_radius = 1;
  config.keep_radius = 1;
  config.max_requests_per_update = 16;
  config.max_in_flight = 16;
  const ProductionTerrainGenerator generator{production_sampler()};
  ChunkStreamer streamer{jobs, ChunkStreamer::Generator{}, config};
  streamer.reset_generator(
      [generator](ChunkCoord address, const ws::jobs::CancelToken& cancel) {
        return generator.generate(address, cancel);
      },
      voxel::production_plan_contains);
  CHECK(voxel::production_plan_contains(ChunkCoord{127, 127}));
  CHECK_FALSE(voxel::production_plan_contains(ChunkCoord{128, 127}));
  CHECK_FALSE(voxel::production_plan_contains(ChunkCoord{127, 128}));
  CHECK_FALSE(voxel::production_plan_contains(ChunkCoord{128, 128}));
  World world;
  streamer.update(world, 2047.0f, 2047.0f);

  // Of the nine addresses around the southeast corner, four fit completely.
  CHECK(streamer.stats().requests == 4);
  REQUIRE(pump_until(streamer, world, 2047.0f, 2047.0f,
                     [&] { return world.has_chunk(127, 127); }));
  CHECK(streamer.stats().requests == 4);
  CHECK(streamer.stats().failures == 0);
}


TEST_CASE("archipelago chunks use v3 identity and empty cells are cheap ocean") {
  constexpr std::uint32_t seed = 0xA11CEu;
  const auto seed_sampler = voxel::make_archipelago_seed_sampler(seed);
  const voxel::ProductionTerrainGenerator generator{
      seed_sampler, voxel::terrain_world_profile::settings(),
      voxel::terrain_world_profile::layout(),
      voxel::terrain_world_profile::kArchipelagoGeneratorVersion};
  REQUIRE(generator.is_archipelago());
  CHECK(generator.generator_version() ==
        voxel::terrain_world_profile::kArchipelagoGeneratorVersion);
  CHECK(generator.contains({0, 0}));
  CHECK(generator.contains({100000, -100000}));
  CHECK_FALSE(generator.contains({
      std::numeric_limits<int>::max(), std::numeric_limits<int>::min()}));

  const voxel::IslandLayout layout{seed};
  bool found_empty = false;
  std::int64_t ocean_x = 0;
  std::int64_t ocean_z = 0;
  for (std::int64_t z = 2; z < 20 && !found_empty; ++z) {
    for (std::int64_t x = 2; x < 20; ++x) {
      if (!layout.cell(x, z)) {
        ocean_x = x * voxel::IslandLayout::kCellPitch;
        ocean_z = z * voxel::IslandLayout::kCellPitch;
        found_empty = true;
        break;
      }
    }
  }
  REQUIRE(found_empty);
  const auto intersections = layout.intersecting(
      ocean_x - 8, ocean_z - 8, ocean_x + 24, ocean_z + 24);
  REQUIRE_FALSE(intersections.overflow);
  REQUIRE(intersections.empty());

  const ws::world::ChunkCoord ocean_chunk{
      static_cast<int>(ocean_x / voxel::kChunkSizeX),
      static_cast<int>(ocean_z / voxel::kChunkSizeZ)};
  const auto generated = generator.generate(ocean_chunk);
  REQUIRE(generated.has_value());
  CHECK(generated->generator_version ==
        voxel::terrain_world_profile::kArchipelagoGeneratorVersion);
  CHECK(cell(*generated, 0, 4, 0) == Block::sand);
  CHECK(cell(*generated, 0, 5, 0) == Block::water);
  CHECK(cell(*generated, 0, 12, 0) == Block::water);
  CHECK(cell(*generated, 0, 13, 0) == Block::air);

  const auto starting_island = layout.cell(0, 0);
  REQUIRE(starting_island.has_value());
  const int spawn_x = static_cast<int>(
      starting_island->origin_x + voxel::IslandLayout::kIslandSize / 2);
  const int spawn_z = static_cast<int>(
      starting_island->origin_z + voxel::IslandLayout::kIslandSize / 2);
  const auto start_address = ws::world::block_of(
      spawn_x, 0, spawn_z, voxel::kChunkSizeX, voxel::kChunkSizeZ);
  // The first request to this island initializes its whole-world hydrology
  // graph. Race that cold path through original and copied generators: the
  // shared island cache must publish one sampler and WorldSampler's call_once
  // must build the immutable routing graph exactly once.
  const voxel::ProductionTerrainGenerator copied_generator = generator;
  std::array<std::unique_ptr<Chunk>, 4> concurrent_starts{};
  std::array<bool, 4> concurrent_start_ok{};
  std::array<std::thread, 4> start_workers{};
  for (std::size_t i = 0; i < start_workers.size(); ++i) {
    start_workers[i] = std::thread([&, i] {
      const auto& selected = (i & 1u) == 0u ? generator : copied_generator;
      auto generated_start = selected.generate(start_address.chunk);
      if (generated_start) {
        concurrent_starts[i] =
            std::make_unique<Chunk>(std::move(*generated_start));
        concurrent_start_ok[i] = true;
      }
    });
  }
  for (auto& worker : start_workers) worker.join();
  for (std::size_t i = 0; i < concurrent_starts.size(); ++i) {
    REQUIRE(concurrent_start_ok[i]);
    REQUIRE(concurrent_starts[i] != nullptr);
    check_same_content(*concurrent_starts[0], *concurrent_starts[i]);
  }
  const Chunk& start_chunk = *concurrent_starts[0];
  CHECK(start_chunk.generator_version ==
        voxel::terrain_world_profile::kArchipelagoGeneratorVersion);
  const int local_x = spawn_x - start_address.chunk.x * voxel::kChunkSizeX;
  const int local_z = spawn_z - start_address.chunk.z * voxel::kChunkSizeZ;
  int ground_y = -1;
  for (int y = voxel::kWorldHeight - 1; y >= 0; --y) {
    const Block block = cell(start_chunk, local_x, y, local_z);
    if (block != Block::air && block != Block::water) {
      ground_y = y;
      break;
    }
  }
  REQUIRE(ground_y >= 32);  // the central landing shelf is at least 32 blocks high
  CHECK(cell(start_chunk, local_x, ground_y, local_z) != Block::water);
  CHECK(cell(start_chunk, local_x, ground_y + 1, local_z) == Block::air);

  // Run the same safe-spawn search used by the loader against the archipelago
  // generator. The center shelf is already hydrology-warm from the concurrent
  // cold-start above, so this checks the full spawn/feature path without paying
  // for another island graph.
  const auto safe_spawn = voxel::find_production_spawn(
      generator, spawn_x, spawn_z);
  REQUIRE(safe_spawn.has_value());
  CHECK(std::abs(safe_spawn->x - spawn_x) <= 64);
  CHECK(std::abs(safe_spawn->z - spawn_z) <= 64);
  CHECK(safe_spawn->ground_y >= 33);
  const World empty_world;
  const auto spawn_neighborhood =
      voxel::production_spawn_neighborhood(empty_world, *safe_spawn);
  CHECK(spawn_neighborhood.required == 9u);
  CHECK(spawn_neighborhood.resident == 0u);

  // Exercise the recommended two-island case end to end. For this fixed seed,
  // cells (0,0) and (1,0) are both populated. Their guaranteed gap must remain
  // analytic ocean, while the second island gets an independent cold sampler
  // and hydrology graph when its first real chunk is requested.
  const auto second_island = layout.cell(1, 0);
  REQUIRE(second_island.has_value());
  const std::int64_t first_east =
      starting_island->origin_x + voxel::IslandLayout::kIslandSize;
  const std::int64_t second_west = second_island->origin_x;
  REQUIRE(second_west > first_east);
  CHECK(second_west - first_east >= 2048);

  const int ocean_x = static_cast<int>((first_east + second_west) / 2);
  const int ocean_z = static_cast<int>(
      starting_island->origin_z + voxel::IslandLayout::kIslandSize / 2);
  const auto ocean_gap_address = ws::world::block_of(
      ocean_x, 0, ocean_z, voxel::kChunkSizeX, voxel::kChunkSizeZ);
  const auto gap_chunk = generator.generate(ocean_gap_address.chunk);
  REQUIRE(gap_chunk.has_value());
  const int gap_local_x =
      ocean_x - ocean_gap_address.chunk.x * voxel::kChunkSizeX;
  const int gap_local_z =
      ocean_z - ocean_gap_address.chunk.z * voxel::kChunkSizeZ;
  CHECK(cell(*gap_chunk, gap_local_x, 4, gap_local_z) == Block::sand);
  CHECK(cell(*gap_chunk, gap_local_x, 5, gap_local_z) == Block::water);
  CHECK(cell(*gap_chunk, gap_local_x, 12, gap_local_z) == Block::water);
  CHECK(cell(*gap_chunk, gap_local_x, 13, gap_local_z) == Block::air);

  const int second_spawn_x = static_cast<int>(
      second_island->origin_x + voxel::IslandLayout::kIslandSize / 2);
  const int second_spawn_z = static_cast<int>(
      second_island->origin_z + voxel::IslandLayout::kIslandSize / 2);
  const auto second_address = ws::world::block_of(
      second_spawn_x, 0, second_spawn_z,
      voxel::kChunkSizeX, voxel::kChunkSizeZ);
  REQUIRE(generator.contains(second_address.chunk));
  const auto second_cold_start = std::chrono::steady_clock::now();
  const auto second_chunk = generator.generate(second_address.chunk);
  const double second_cold_ms =
      std::chrono::duration<double, std::milli>(
          std::chrono::steady_clock::now() - second_cold_start).count();
  MESSAGE("second populated island cold chunk + hydrology initialization: ",
          second_cold_ms, " ms");
  REQUIRE(second_chunk.has_value());
  CHECK(second_chunk->generator_version ==
        voxel::terrain_world_profile::kArchipelagoGeneratorVersion);
  const int second_local_x =
      second_spawn_x - second_address.chunk.x * voxel::kChunkSizeX;
  const int second_local_z =
      second_spawn_z - second_address.chunk.z * voxel::kChunkSizeZ;
  int second_ground_y = -1;
  for (int y = voxel::kWorldHeight - 1; y >= 0; --y) {
    const Block block = cell(*second_chunk, second_local_x, y, second_local_z);
    if (block != Block::air && block != Block::water) {
      second_ground_y = y;
      break;
    }
  }
  REQUIRE(second_ground_y >= 32);
  CHECK(cell(*second_chunk, second_local_x, second_ground_y + 1,
             second_local_z) == Block::air);

  // Exercise the generated coast, not only the pure lattice math. At 64 blocks
  // from the western edge this is inside the guaranteed 128-block ocean rim.
  const int rim_x = static_cast<int>(starting_island->origin_x + 64);
  const int rim_z = static_cast<int>(
      starting_island->origin_z + voxel::IslandLayout::kIslandSize / 2);
  const auto rim_address = ws::world::block_of(
      rim_x, 0, rim_z, voxel::kChunkSizeX, voxel::kChunkSizeZ);
  const auto rim_chunk = generator.generate(rim_address.chunk);
  REQUIRE(rim_chunk.has_value());
  const int rim_local_x = rim_x - rim_address.chunk.x * voxel::kChunkSizeX;
  const int rim_local_z = rim_z - rim_address.chunk.z * voxel::kChunkSizeZ;
  CHECK(cell(*rim_chunk, rim_local_x, 4, rim_local_z) == Block::sand);
  CHECK(cell(*rim_chunk, rim_local_x, 5, rim_local_z) == Block::water);
  CHECK(cell(*rim_chunk, rim_local_x, 12, rim_local_z) == Block::water);
  CHECK(cell(*rim_chunk, rim_local_x, 13, rim_local_z) == Block::air);

  // Revisit the start and coast regions after the cold concurrent build.
  // Output must not depend on the order in which regions are requested.
  const auto repeated_start = generator.generate(start_address.chunk);
  REQUIRE(repeated_start.has_value());
  check_same_content(start_chunk, *repeated_start);
  const auto repeated_rim = generator.generate(rim_address.chunk);
  REQUIRE(repeated_rim.has_value());
  check_same_content(*rim_chunk, *repeated_rim);
  const auto repeated_second = generator.generate(second_address.chunk);
  REQUIRE(repeated_second.has_value());
  check_same_content(*second_chunk, *repeated_second);
}

