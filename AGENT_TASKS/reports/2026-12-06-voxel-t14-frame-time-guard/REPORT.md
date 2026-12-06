# T1.4 - Frame-time guard

Date: 2026-12-06
Task: `docs/VOXEL_GAME_PRODUCTION_PLAN.md` Phase 1, T1.4 - "Keep `perf.hpp`
counters; verify no regression vs T0.3 baseline."

## What changed

Nothing in code. T1.4 is a verification task: the plan's Phase 1
acceptance ("behavior unchanged") is now backed by a measurement, and the
measurement is stored where later perf tasks can compare against it.

- `apps/voxel_game/src/perf.hpp` - unchanged; its counters (update /
  wall-frame / GPU p50/p95/p99, the rolling 8192-sample window) still
  reach the log through `bench::finish`, confirmed by every capture
  below. Verified by reading the TU and by the `bench:percentiles`
  lines it emits.
- `docs/VOXEL_GAME_PRODUCTION_PLAN.md` - T1.4 ticked.
- `apps/voxel_game/README.md` - Known limits: the perf-baseline entry
  now names both the llvmpipe table and the new hardware dev-host
  capture, and records the measured noise band so a later task does not
  chase a single-run delta as a regression.
- `benchmark-results/voxel-baseline/` - six raw hardware captures, a
  derived noise-band record, and a README section (below).

## Commands run

Protocol, unchanged from T0.3 (fixed seed 0xC0FFEE / 12648430, fixed
camera, `bench:launch,...,width=1280,height=720,vsync=off`):

```
WS_VOXEL_BENCH=23            # 3 s warm-up + 20 s measured
WS_VOXEL_BENCH_MODE=scale
WS_VOXEL_BENCH_VSYNC=0
WS_VOXEL_BENCH_DISTANCE=<64|128|256>
```

Compared `voxel_game.exe` built at `10996e02c` (before T1.2, the
1868-line `main.cpp` monolith) against the build at `28a9f95ff` (T1.2 +
T1.3 + the `/WX` fixes), interleaved before/after at each distance, then
two further repeats of the distance-64 pair to measure the noise band.
Preserved copies: `E:\ClaudeTemp\voxel_game_before_t14.exe`,
`E:\ClaudeTemp\voxel_game_after_t14.exe`; raw logs and the derived table
in `benchmark-results/voxel-baseline/`.

All six interleaved runs exited 0.

## Results - the llvmpipe half (already recorded)

The T1.2 report's T1.4 section compared the same two code states on the
Linux baseline host: generation 310.6 -> 313.0 ms/chunk-normalized
1.213 -> 1.223, meshing 881.2 -> 886.9 ms (3.442 -> 3.464 ms/chunk),
upload 46.96 -> 49.00 ms, update p50/p95 0.235/0.292 -> 0.254/0.327 ms,
wall p50 33.8/66.0/65.1 -> 34.6/66.4/66.7 ms, gpu p50 62.7 -> 62.5 ms.
No regression, inside that host's noise band. That half is why T1.4's
own comparison is *not* re-run here - the interesting gap was the
hardware side.

## Results - the hardware half (new; this is the T0.3 baseline's gap)

The T0.3 README states that the llvmpipe numbers "do NOT predict
hardware-GPU frame times" and that a hardware baseline "must be
re-captured". This is that capture - on the dev host, which is *below*
the declared target machine, so it is a dev-host guard, not the Phase 4
qualification run.

Environment: Windows 10 19045, MSVC 14.51.36231, `cmake --preset debug`
(`/Od /RTC1`, so pessimistic vs release), AMD Radeon R7 200 Series.

| dist | build | gen ms (ms/chunk) | mesh ms (ms/chunk) | upload ms | update p50/p95/p99 | wall p50/p95/p99 | gpu p50 |
|---|---|---|---|---|---|---|---|
| 64 | before | 608.4 (2.377) | 1035.3 (4.044) | 112.50 | .233/.546/1.051 | 1.179/2.927/5.400 | 0.882 |
| 64 | after | 626.1 (2.446) | 1065.4 (4.162) | 100.92 | .241/.574/1.010 | 1.187/2.856/5.258 | 0.882 |
| 128 | before | 633.5 (2.475) | 1041.0 (4.066) | 92.25 | .338/.667/1.917 | 1.603/4.036/6.542 | 1.303 |
| 128 | after | 622.8 (2.433) | 1068.4 (4.174) | 97.42 | .347/.662/2.327 | 1.606/3.935/6.577 | 1.304 |
| 256 | before | 612.6 (2.393) | 1094.5 (4.275) | 118.30 | .333/.597/1.674 | 1.592/3.843/6.434 | 1.294 |
| 256 | after | 627.2 (2.450) | 1034.0 (4.039) | 98.85 | .342/.577/1.695 | 1.585/3.739/5.726 | 1.294 |

### Noise band (three runs of each build at distance 64)

Same-build spread (max-min / mean), from
`hardware-windows-noise-distance-64.txt`:

| column | before | after |
|---|---|---|
| startup generation ms | 3.9 % | 4.6 % |
| CPU meshing ms | 11.8 % | 6.9 % |
| CPU upload ms | 26.5 % | 12.9 % |
| update p50 ms | 0.9 % | 2.6 % |
| update p95 ms | 6.9 % | 26.7 % |
| update p99 ms | 3.1 % | 34.5 % |
| wall p95 ms | 8.0 % | 21.3 % |
| gpu p50/p95/p99 ms | identical to 3 decimals | identical |

### Verdict

- **Every cross-commit delta sits inside the same-build noise band.**
  gen -1.7..+2.9 %, mesh -5.5..+2.9 %, upload -16.4..+5.6 %,
  update p95 -3.4..+5.1 %, wall p50 -0.4..+0.7 %, wall p95 -2.7..-2.4 %
  (all distances), gpu p50 ±0.1 %. Measured same-build spreads are
  4-26 % for the startup columns and 7-35 % for update p95/p99, so
  none of these deltas means anything on its own.
- **The one cell the 5 % rule would flag** - update p95 at distance 64,
  +5.1 % (0.546 -> 0.574 ms) - is inside the band by a wide margin: the
  *after* build alone spans 0.439-0.581 ms across three runs (26.7 %),
  so its high run is slower than the before build's high run.
- **update p50 at distance 64 does shift consistently** (+3 %, mean
  0.232 -> 0.239 ms). It is the one real-looking signal, and it is a
  7 us absolute change - 0.6 % of a 1.18 ms frame, three orders of
  magnitude below the plan's budget. No justification needed, but
  recorded so the next capture knows the floor.
- **GPU submission cost is bit-identical** across all six runs of both
  builds (p50 0.882, p95 0.888, p99 0.892/0.893 ms at distance 64 -
  the last differing by one sample in the rolling window). Only
  `main.cpp` and `renderer.cpp` recompiled between the two builds, and
  the render path is measurably untouched: T1.2 moved code out of
  `main.cpp` without changing what is submitted.
- Well inside the section 11 budget on this host: p95 2.9-4.0 ms and
  p99 5.3-6.6 ms at every distance against 16.7 / 25 ms.

## Follow-ups recorded

1. **Phase 4 still needs a capture on a machine meeting the section 11
   target.** This host's Radeon R7 200 is 2014-era; its absolute numbers
   are not a qualification run, only a before/after guard. Noted in
   `apps/voxel_game/README.md` Known limits and in the baseline README.
2. **Distance-256 runs on this host occasionally die with
   `VK_ERROR_DEVICE_LOST`** (`[ERROR] gfx: vkQueueSubmit failed (VkResult
   -4)`, exit 3) after several clean runs - observed three times during
   this task, twice at distance 256 and once mid-capture. It is not
   deterministic, not tied to a commit, and did not recur across the
   six interleaved runs used for the verdict. Recorded in the baseline
   README so the next perf task re-runs before calling it a regression.
   Worth a look if it ever becomes reproducible.

## Docs updated

- `docs/VOXEL_GAME_PRODUCTION_PLAN.md` - T1.4 ticked (Phase 1 complete:
  T1.1-T1.4; acceptance "main.cpp < 500 lines, behavior unchanged,
  tests from T0.1 still pass" was met by T1.2/T1.3 and is now measured
  by T1.4).
- `apps/voxel_game/README.md` - Known limits, perf-baseline entry.
- `benchmark-results/voxel-baseline/README.md` - hardware dev-host
  section + the noise-band caveat on the 5 % rule.
- `AGENT_TASKS/reports/2026-12-06-voxel-t12-decomposition/REPORT.md` -
  pointer from its T1.4 section to this report.
- `apps/voxel_game/VOXEL_ENGINE_ROADMAP.md` - no matching box; the
  milestone-1 perf items (bench protocol, GPU timestamp queries, the
  "verify CPU/GPU suites" and "compare against baseline" items) were
  already ticked by T0.3.

## Verification

No source, no build, no test-target change, so the suite result at
`28a9f95ff` stands (2383/2383 green, including the T1.3
`test_voxel_session` suite and the opt-in GPU frame harness); `check_deps`
needs no re-run because no dependency was added. The bench app's own
exit path (`request_stop()` after `bench_.finish()`) is what makes these
six scripted captures safe.