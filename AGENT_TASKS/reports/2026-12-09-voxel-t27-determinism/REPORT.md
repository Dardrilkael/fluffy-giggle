# T2.7 — production-generation determinism acceptance

Date: 2026-12-09

Status: the deterministic generation matrix and supporting cases pass; full Phase 2 walking/performance acceptance remains open.

## Scope

T2.7 adds acceptance coverage without changing the T2.6 production algorithm or any public/reusable API. The test uses the real `ProductionTerrainGenerator`, real `ws::jobs::JobSystem` workers, owner-thread completion drains, and the real `ChunkStreamer`/`World` eviction path.

The generated address map is ordered by `ws::world::ChunkAddressLess`. Completion order affects only which owned Result is integrated next; it never becomes feature, storage or comparison iteration order. No unordered-container change was needed.

## Matrix

- Seed: `0xC0FFEE`.
- Area: signed chunk X/Z `[-2,2]`, a 5×5 = 25-chunk area.
- Canonical run: cold sampler; its first request pays whole-plan hydrology initialization.
- Independent warm run: a distinct sampler is explicitly pre-warmed before any result chunk is generated, then reproduces all 25 canonical chunks.
- Copied sampler run: a real `WorldSampler` copy shares the immutable plan cache and reproduces all chunks and accepted feature-site lists.
- Concurrent matrix: 20 deterministic `std::mt19937`-seeded request shuffles at each worker configuration:
  - 1 worker;
  - 2 workers;
  - 4 workers;
  - default worker count (4 on this host).
- Matrix total: 20 × 4 × 25 = **2,000 generated chunks**.
- Alternate matrix requests use the original and copied samplers. Neighboring chunks therefore execute concurrently through both objects.
- `JobSystem::wait_all()` waits for terminal work; owner-thread `drain()` integrates callbacks in actual completion order. The test also drains until all expected completions arrive, accounting for a terminal notification preceding its marshal post.

Every matrix result is compared against its canonical address. Comparisons cover:

- signed chunk coordinate;
- generator version 2 and content version 1;
- every block byte, including tree/ruin/village output;
- every column's biome and feature flags;
- mesh-dirty and meshing section masks;
- pure-generation revision, dirty flags and lifecycle.

## Cancellation and eviction/reload

A pre-cancelled request returns `ws::jobs::JobError::cancelled`. Clearing that token and retrying the same address reproduces the canonical chunk exactly; no sampler or result state is poisoned by cancellation.

A separate streaming scenario loads the 5×5 area through `ChunkStreamer`, moves the focus to X=1600 until every canonical chunk has been evicted, then returns to the origin and reloads all 25. Regenerated block/metadata/version/mesh-mask content is identical. Streaming legitimately changes owner state, so the test checks the reloaded chunks' expected `kDirty` lifecycle and mesh-dirty flag separately instead of pretending they retain the pure worker's `kGenerating` state.

## Focused verification

Commands:

```powershell
. .\tools\dev-shell.ps1
cmake --build --preset debug --target test_voxel_production_terrain
& build\debug\bin\test_voxel_production_terrain.exe `
  --test-case="production generation is byte-identical*"
```

Result: **1/1 selected test case passed; 1,083,839/1,083,839 assertions passed; 0 failed**. The other six test cases in the binary were excluded by that focused filter, not skipped by the full suite. The log confirms worker counts 1, 2, 4 and default=4.

This is correctness acceptance, not a performance benchmark. No production implementation changed, so no new frame-time or generation-speed claim is made. The T2.6 benchmark's host-configuration caveat remains unchanged.

## Complete Debug gate

```powershell
. .\tools\dev-shell.ps1
cmake --build --preset debug
ctest --preset debug --output-on-failure 1> build\debug\voxel-t27-full-ctest.txt
```

Result: **2461/2461 tests passed; 0 failed**, in **965.84 seconds**. This includes `check_deps` (passed in 9.30 seconds) and all previously filtered test cases.

## Documentation

Updated the production-plan T2.7 entry, voxel architecture/roadmap/README and `apps/CLAUDE.md`. Added this report. No generated binaries, archives or unrelated scratch files are included.

## Open follow-ups

- T2.8 owns safe sampler-based spawn, finite boundaries, collision behavior around unloaded chunks, loading progress and the scripted ten-minute walk.
- The full Phase 2 acceptance gate still requires bounded walking memory, queue/frame measurements, seam/stall inspection and declared-target-GPU evidence.
- No persistence migration, public API change, public telemetry, relay or release action was introduced.
