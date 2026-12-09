// Opt-in Release timing for production-plan T2.6. Every cumulative-pass
// timing includes the same warm typed halo sample and all preceding passes.
// Byte comparison is measured separately; this is not a frame-time benchmark.

#include "perf.hpp"
#include "production_terrain.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <stdexcept>
#include <vector>

namespace {

using voxel::Chunk;
using voxel::ProductionPass;
using voxel::ProductionTerrainGenerator;
using Clock = std::chrono::steady_clock;

constexpr std::uint32_t kSeed = 0xC0FFEEu;
constexpr int kDefaultRounds = 5;

[[nodiscard]] const char* pass_name(ProductionPass pass) {
  switch (pass) {
    case ProductionPass::sampled_terrain: return "sampled_terrain";
    case ProductionPass::biome_surface: return "biome_surface";
    case ProductionPass::caves: return "caves";
    case ProductionPass::ores: return "ores";
    case ProductionPass::decorations: return "decorations";
    case ProductionPass::fluid_fill: return "fluid_fill";
  }
  throw std::invalid_argument("unknown production pass");
}

[[nodiscard]] std::vector<ws::world::ChunkCoord> addresses() {
  std::vector<ws::world::ChunkCoord> result;
  result.reserve(9);
  for (int z = -1; z <= 1; ++z) {
    for (int x = -1; x <= 1; ++x) result.push_back({x, z});
  }
  return result;
}

[[nodiscard]] Chunk generate(ProductionTerrainGenerator& generator,
                             ws::world::ChunkCoord address,
                             ProductionPass pass) {
  auto result = generator.generate_to(address, pass);
  if (!result) throw std::runtime_error(result.error().message);
  return std::move(*result);
}

[[nodiscard]] bool same_payload(const Chunk& a, const Chunk& b) {
  if (a.coord != b.coord || a.generator_version != b.generator_version ||
      a.content_version != b.content_version ||
      a.state.revision != b.state.revision || a.state.dirty != b.state.dirty ||
      a.state.lifecycle != b.state.lifecycle || a.blocks != b.blocks ||
      a.columns.size() != b.columns.size()) {
    return false;
  }
  for (std::size_t i = 0; i < a.columns.size(); ++i) {
    if (a.columns[i].biome != b.columns[i].biome ||
        a.columns[i].feature_flags != b.columns[i].feature_flags) {
      return false;
    }
  }
  return true;
}

}  // namespace

int main(int argc, char** argv) {
  try {
    const int rounds = argc > 1 ? std::max(1, std::atoi(argv[1]))
                                : kDefaultRounds;
    const auto coords = addresses();

    const auto construction_start = Clock::now();
    auto sampler = voxel::make_production_sampler(kSeed);
    ProductionTerrainGenerator generator(std::move(sampler));
    const double construction_ms = voxel::perf::ms_since(construction_start);

    // The first sampled-terrain request pays the one-time whole-plan
    // hydrology/erosion initialization as well as typed sampling and the pass.
    const auto cold_start = Clock::now();
    const Chunk cold = generate(generator, {0, 0},
                                ProductionPass::sampled_terrain);
    const double cold_sample_ms = voxel::perf::ms_since(cold_start);
    const auto warm_start = Clock::now();
    const Chunk warm = generate(generator, {0, 0},
                                ProductionPass::sampled_terrain);
    const double warm_sample_ms = voxel::perf::ms_since(warm_start);
    if (!same_payload(cold, warm)) {
      throw std::runtime_error("cold and warm sampled chunks differ");
    }

#ifdef WS_VOXEL_BENCH_CONFIGURATION
    constexpr const char* configuration = WS_VOXEL_BENCH_CONFIGURATION;
#else
    constexpr const char* configuration = "unknown";
#endif
    std::printf(
        "production-generation-config,configuration=%s,seed=%u,"
        "chunks=%zu,rounds=%d,origin=-1:-1,extent=3x3,height=%d,"
        "sampler_construction_ms=%.3f,cold_hydrology_sample_base_ms=%.3f,"
        "warm_sample_base_ms=%.3f\n",
        configuration, kSeed, coords.size(), rounds, voxel::kWorldHeight,
        construction_ms, cold_sample_ms, warm_sample_ms);

    std::vector<Chunk> canonical;
    double compare_ms = 0.0;
    std::size_t compared_chunks = 0;
    for (int pass_index = 0;
         pass_index <= static_cast<int>(ProductionPass::fluid_fill);
         ++pass_index) {
      const auto pass = static_cast<ProductionPass>(pass_index);
      voxel::perf::FrameTimeWindow timings;
      std::uint64_t resident_bytes = 0;
      for (int round = 0; round < rounds; ++round) {
        std::vector<Chunk> generated;
        generated.reserve(coords.size());
        for (const auto address : coords) {
          const auto start = Clock::now();
          generated.push_back(generate(generator, address, pass));
          timings.add(voxel::perf::ms_since(start));
        }
        if (round == 0) {
          for (const auto& chunk : generated) {
            resident_bytes += chunk.blocks.capacity() * sizeof(voxel::Block);
          }
        }
        if (pass == ProductionPass::fluid_fill) {
          const auto compare_start = Clock::now();
          if (round == 0) {
            canonical = std::move(generated);
          } else {
            for (std::size_t i = 0; i < canonical.size(); ++i) {
              if (!same_payload(canonical[i], generated[i])) {
                throw std::runtime_error("production rounds differ");
              }
            }
            compared_chunks += coords.size();
          }
          compare_ms += voxel::perf::ms_since(compare_start);
        }
      }
      const auto p = timings.percentiles();
      std::printf(
          "production-generation-pass,name=%s,samples=%zu,"
          "cumulative_p50_ms=%.3f,cumulative_p95_ms=%.3f,"
          "cumulative_p99_ms=%.3f,block_bytes_per_round=%llu\n",
          pass_name(pass), timings.sample_count(), p.p50_ms, p.p95_ms,
          p.p99_ms, static_cast<unsigned long long>(resident_bytes));
      std::fflush(stdout);
    }

    // The comparison counter already includes all nine chunks per repeat.
    std::printf(
        "production-generation-compare,chunks=%zu,total_ms=%.3f,"
        "average_ms=%.6f,identical=1\n",
        compared_chunks, compare_ms,
        compared_chunks == 0 ? 0.0 : compare_ms / compared_chunks);
    return 0;
  } catch (const std::exception& exception) {
    std::fprintf(stderr, "production generation benchmark failed: %s\n",
                 exception.what());
    return 1;
  }
}
