# Voxel Game Benchmark Results

**Date**: 2026-11-26  
**Branch**: `feature/voxel-inventory-crafting` (commit `a3d2b66ba`)  
**GPU**: AMD Radeon R7 200 Series  
**Resolution**: 1280×720, 2 swapchain images, 2 frames in flight, FIFO present  
**Benchmark Duration**: 12 seconds (4 phases × 3s each)

---

## Benchmark Configuration

Environment variable: `WS_VOXEL_BENCH=12`

Phases (3s each):
1. **spin** - Camera rotates, then moves forward
2. **still** - No input (idle)
3. **move** - Forward + sprint + slight rotation
4. **edit** - Look down (triggers block edits → mesh rebuilds)

---

## Release Build Results (Optimized)

### Per-Phase Averages (1-second windows)

| Phase | FPS | Frame MS | Physics MS | Mesh CPU MS | Upload MS | Draw MS | GPU Frame MS |
|-------|-----|----------|------------|-------------|-----------|---------|--------------|
| spin  | 75.3 | 0.093 | 0.008 | 0.000 | 0.000 | 0.016 | 1.68 |
| still | 75.0 | 0.125 | 0.010 | 0.000 | 0.000 | 0.019 | 1.70 |
| move  | 75.0 | 0.116 | 0.010 | 0.000 | 0.000 | 0.017 | 1.65 |
| edit  | 74.0 | 0.100 | 0.008 | 0.055 | 0.005 | 0.010 | 1.10 |

### CPU Frame Time Percentiles (ms)

| Phase | Samples | p50 | p95 | p99 |
|-------|---------|-----|-----|-----|
| spin  | 226 | 0.065 | 0.202 | 0.652 |
| still | 225 | 0.095 | 0.231 | 0.397 |
| move  | 226 | 0.093 | 0.225 | 0.297 |
| edit  | 222 | 0.067 | 0.222 | 0.532 |

### GPU Frame Time Percentiles (ms)

| Phase | Samples | p50 | p95 | p99 |
|-------|---------|-----|-----|-----|
| spin  | 223 | 1.652 | 2.058 | 2.660 |
| still | 225 | 1.696 | 1.700 | 1.706 |
| move  | 226 | 1.684 | 1.819 | 1.837 |
| edit  | 222 | 1.335 | 1.435 | 1.436 |

### Edit Phase Detail (mesh rebuilds)
| Second | Upload Bytes | Vertices | Indices | Jobs | Growths | Draws | Tris | Chunks Vis |
|--------|-------------|----------|---------|------|---------|-------|------|------------|
| 10.0   | 41,344      | 1,088    | 1,632   | 2    | 1       | 58    | 4,658 | 9          |
| 11.0   | 106,096     | 2,792    | 4,188   | 5    | 0       | 30    | 2,352 | 4          |
| 12.0   | 85,120      | 2,240    | 3,360   | 4    | 0       | 23    | 2,010 | 3          |

---

## Debug Build Results (Same Code, No Optimizations)

### Per-Phase Averages (1-second windows)

| Phase | FPS | Frame MS | Physics MS | Mesh CPU MS | Upload MS | Draw MS | GPU Frame MS |
|-------|-----|----------|------------|-------------|-----------|---------|--------------|
| spin  | 76.3 | 0.292 | 0.028 | 0.000 | 0.000 | 0.065 | 1.68 |
| still | 75.0 | 0.435 | 0.043 | 0.000 | 0.000 | 0.108 | 1.72 |
| move  | 74.3 | 0.584 | 0.050 | 0.000 | 0.000 | 0.122 | 1.72 |
| edit  | 75.0 | 0.831 | 0.064 | 0.417 | 0.034 | 0.079 | 1.43 |

### CPU Frame Time Percentiles (ms)

| Phase | Samples | p50 | p95 | p99 |
|-------|---------|-----|-----|-----|
| spin  | 229 | 0.278 | 0.504 | 0.930 |
| still | 225 | 0.309 | 1.077 | 1.627 |
| move  | 223 | 0.473 | 1.124 | 1.606 |
| edit  | 225 | 0.592 | 2.432 | 5.976 |

### GPU Frame Time Percentiles (ms)

| Phase | Samples | p50 | p95 | p99 |
|-------|---------|-----|-----|-----|
| spin  | 226 | 1.666 | 2.035 | 2.571 |
| still | 225 | 1.691 | 2.517 | 2.592 |
| move  | 223 | 1.697 | 2.282 | 2.751 |
| edit  | 225 | 1.376 | 2.004 | 2.059 |

---

## Release vs Debug Comparison

| Metric | Release | Debug | Speedup |
|--------|---------|-------|---------|
| Steady-state frame (still) | 0.125 ms | 0.435 ms | **3.5×** |
| Movement frame (move) | 0.116 ms | 0.584 ms | **5.0×** |
| Edit frame (mesh rebuild) | 0.100 ms | 0.831 ms | **8.3×** |
| p99 frame time (edit) | 0.532 ms | 5.976 ms | **11.2×** |
| GPU frame (steady) | 1.70 ms | 1.69 ms | ~same (GPU-bound) |
| **Startup generation** | **12.8 ms** | **157.8 ms** | **12.3×** |

---

## Key Observations

1. **GPU is the bottleneck** in steady state (~1.7 ms/frame) - both builds hit the same GPU limit
2. **Debug CPU overhead** adds 0.3–0.7 ms/frame in steady state, 2–6 ms during edits
3. **Edit phase** shows largest debug penalty: meshing code paths unoptimized without `-O2`
4. **Release build** achieves consistent 75 FPS (13.3 ms budget) with massive headroom
5. **Startup** generation is 12× faster in release (chunk generation + initial meshing)

---

## Raw Benchmark Output (Release)

```
phase,sec,fps,frame_ms,phys_ms,mesh_cpu_ms,upload_cpu_ms,draw_submit_ms,gpu_frame_ms,gpu_samples,upload_bytes,mesh_vertices,mesh_indices,mesh_jobs,staging_growths,draws,tris,bodies,meshes,chunkvis
spin,1.0,76.0,0.119,0.008,0.000,0.000,0.023,1.676,73,0,0,0,0,0,98,7506,0,381,22
spin,2.0,75.0,0.082,0.008,0.000,0.000,0.011,1.578,75,0,0,0,0,0,168,16354,0,381,23
spin,3.0,75.0,0.078,0.008,0.000,0.000,0.014,1.779,75,0,0,0,0,0,162,11366,0,381,26
bench:percentiles,spin,n=226,window=226,p50_ms=0.065,p95_ms=0.202,p99_ms=0.652,gpu_n=223,gpu_p50_ms=1.652,gpu_p95_ms=2.058,gpu_p99_ms=2.660
still,4.0,75.0,0.158,0.011,0.000,0.000,0.024,1.703,75,0,0,0,0,0,162,11366,0,381,26
still,5.0,75.0,0.092,0.009,0.000,0.000,0.014,1.697,75,0,0,0,0,0,162,11366,0,381,26
still,6.0,75.0,0.124,0.009,0.000,0.000,0.019,1.697,75,0,0,0,0,0,162,11366,0,381,26
bench:percentiles,still,n=225,window=225,p50_ms=0.095,p95_ms=0.231,p99_ms=0.397,gpu_n=225,gpu_p50_ms=1.696,gpu_p95_ms=1.700,gpu_p99_ms=1.706
move,7.0,75.0,0.126,0.010,0.000,0.000,0.019,1.779,75,0,0,0,0,0,133,11520,0,381,19
move,8.0,75.0,0.111,0.010,0.000,0.000,0.016,1.675,75,0,0,0,0,0,113,9750,0,381,18
move,9.0,75.0,0.110,0.010,0.000,0.000,0.017,1.512,75,0,0,0,0,0,107,8522,0,381,20
bench:percentiles,move,n=226,window=226,p50_ms=0.093,p95_ms=0.225,p99_ms=0.297,gpu_n=226,gpu_p50_ms=1.684,gpu_p95_ms=1.819,gpu_p99_ms=1.837
edit,10.0,75.0,0.090,0.007,0.049,0.002,0.009,1.433,75,41344,1088,1632,2,1,58,4658,0,381,9
edit,11.0,75.0,0.088,0.008,0.051,0.003,0.009,1.221,75,106096,2792,4188,5,0,30,2352,0,381,4
edit,12.0,73.0,0.122,0.010,0.064,0.009,0.011,0.637,73,85120,2240,3360,4,0,23,2010,0,381,3
bench:percentiles,edit,n=222,window=222,p50_ms=0.067,p95_ms=0.222,p99_ms=0.532,gpu_n=222,gpu_p50_ms=1.335,gpu_p95_ms=1.435,gpu_p99_ms=1.436
bench: done (12.0 s)
```

---

## Raw Benchmark Output (Debug)

```
phase,sec,fps,frame_ms,phys_ms,mesh_cpu_ms,upload_cpu_ms,draw_submit_ms,gpu_frame_ms,gpu_samples,upload_bytes,mesh_vertices,mesh_indices,mesh_jobs,staging_growths,draws,tris,bodies,meshes,chunkvis
spin,1.0,79.0,0.272,0.028,0.000,0.000,0.059,1.643,76,0,0,0,0,0,98,7506,0,381,22
spin,2.0,75.0,0.317,0.028,0.000,0.000,0.070,1.558,75,0,0,0,0,0,168,16354,0,381,23
spin,3.0,75.0,0.315,0.029,0.000,0.000,0.075,1.843,75,0,0,0,0,0,162,11366,0,381,26
bench:percentiles,spin,n=229,window=229,p50_ms=0.278,p95_ms=0.504,p99_ms=0.930,gpu_n=226,gpu_p50_ms=1.666,gpu_p95_ms=2.035,gpu_p99_ms=2.571
still,4.0,75.0,0.278,0.026,0.000,0.000,0.065,1.688,75,0,0,0,0,0,162,11366,0,381,26
still,5.0,75.0,0.378,0.037,0.000,0.000,0.094,1.788,75,0,0,0,0,0,162,11366,0,381,26
still,6.0,75.0,0.648,0.065,0.000,0.000,0.164,1.688,75,0,0,0,0,0,162,11366,0,381,26
bench:percentiles,still,n=225,window=225,p50_ms=0.309,p95_ms=1.077,p99_ms=1.627,gpu_n=225,gpu_p50_ms=1.691,gpu_p95_ms=2.517,gpu_p99_ms=2.592
move,7.0,73.0,0.493,0.043,0.000,0.000,0.112,1.881,73,0,0,0,0,0,133,11520,0,381,19
move,8.0,75.0,0.625,0.050,0.000,0.000,0.126,1.699,75,0,0,0,0,0,113,9750,0,381,18
move,9.0,75.0,0.633,0.056,0.000,0.000,0.127,1.574,75,0,0,0,0,0,107,8522,0,381,20
bench:percentiles,move,n=223,window=223,p50_ms=0.473,p95_ms=1.124,p99_ms=1.606,gpu_n=223,gpu_p50_ms=1.697,gpu_p95_ms=2.282,gpu_p99_ms=2.751
edit,10.0,75.0,0.689,0.057,0.124,0.020,0.092,1.516,75,41344,1088,1632,2,1,58,4658,0,381,9
edit,11.0,75.0,1.059,0.074,0.867,0.041,0.085,1.443,75,106096,2792,4188,5,0,30,2352,0,381,4
edit,12.0,75.0,0.745,0.061,0.260,0.041,0.061,1.324,75,85120,2240,3360,4,0,23,2010,0,381,3
bench:percentiles,edit,n=225,window=225,p50_ms=0.592,p95_ms=2.432,p99_ms=5.976,gpu_n=225,gpu_p50_ms=1.376,gpu_p95_ms=2.004,gpu_p99_ms=2.059
bench: done (12.0 s)
```

---

## Release Build Results (VSync Disabled, Immediate Present)

**Config**: `WS_VOXEL_BENCH=12`, `config.vsync = false` (immediate/mailbox present mode)  
**Resolution**: 1280×720, 2 swapchain images, 2 frames in flight, **immediate present**  
**GPU**: AMD Radeon R7 200 Series  

### Per-Phase Averages (1-second windows)

| Phase | FPS | Frame MS | Physics MS | Mesh CPU MS | Upload MS | Draw MS | GPU Frame MS |
|-------|-----|----------|------------|-------------|-----------|---------|--------------|
| spin  | 851.7 | 0.067 | 0.005 | 0.000 | 0.000 | 0.011 | 0.85 |
| still | 827.0 | 0.067 | 0.003 | 0.000 | 0.000 | 0.011 | 0.87 |
| move  | 860.0 | 0.065 | 0.004 | 0.000 | 0.000 | 0.009 | 0.85 |
| edit  | 1014.3 | 0.071 | 0.005 | 0.057 | 0.004 | 0.006 | 0.69 |

*Averaged from 2 consecutive runs (Run 1 / Run 2)*

### CPU Frame Time Percentiles (ms) — Run 1 / Run 2

| Phase | Samples | p50 | p95 | p99 |
|-------|---------|-----|-----|-----|
| spin  | 2555 / 2544 | 0.054 / 0.040 | 0.139 / 0.063 | 0.231 / 0.154 |
| still | 2484 / 2486 | 0.056 / 0.040 | 0.142 / 0.050 | 0.215 / 0.062 |
| move  | 2485 / 2586 | 0.051 / 0.040 | 0.136 / 0.059 | 0.210 / 0.126 |
| edit  | 2926 / 3042 | 0.043 / 0.049 | 0.172 / 0.187 | 0.338 / 0.361 |

### GPU Frame Time Percentiles (ms) — Run 1 / Run 2

| Phase | Samples | p50 | p95 | p99 |
|-------|---------|-----|-----|-----|
| spin  | 2552 / 2541 | 0.843 / 0.847 | 1.043 / 1.042 | 1.057 / 1.058 |
| still | 2484 / 2486 | 0.872 / 0.873 | 0.877 / 0.877 | 0.882 / 0.880 |
| move  | 2485 / 2586 | 0.839 / 0.835 | 0.936 / 0.935 | 0.943 / 0.943 |
| edit  | 2926 / 3042 | 0.688 / 0.690 | 0.739 / 0.739 | 0.741 / 0.740 |

### Edit Phase Detail (mesh rebuilds) — Run 1 / Run 2
| Second | Upload Bytes | Vertices | Indices | Jobs | Growths | Draws | Tris | Chunks Vis |
|--------|-------------|----------|---------|------|---------|-------|------|------------|
| 10.0   | 1.14M / 1.24M | 30k / 32.7k | 45k / 49k | 55 / 60 | 1 / 1 | 50 | 3,900 | 8 |
| 11.0   | 2.52M / 2.63M | 66.3k / 69.1k | 99.5k / 103.7k | 119 / 124 | 0 | 36 | 2,826 | 6 |
| 12.0   | 2.62M / 2.66M | 68.9k / 70.0k | 103.3k / 105.0k | 123 / 125 | 0 | 30 | 2,352 | 4 |

---

## VSync On vs Off Comparison (Release Build)

| Metric | VSync On (FIFO) | VSync Off (Immediate) | Speedup |
|--------|-----------------|----------------------|---------|
| Steady-state FPS (still) | 75 | **827** | **11×** |
| Movement FPS (move) | 75 | **860** | **11.5×** |
| Edit FPS | 74 | **1014** | **13.7×** |
| CPU frame (still, p50) | 0.095 ms | **0.048 ms** | **2×** |
| CPU frame (edit, p50) | 0.067 ms | **0.046 ms** | **1.5×** |
| GPU frame (still, p50) | 1.70 ms | **0.87 ms** | **2×** |
| GPU frame (edit, p50) | 1.34 ms | **0.69 ms** | **1.9×** |
| GPU p99 (still) | 1.71 ms | **0.88 ms** | **1.9×** |

**Key finding**: With VSync disabled, the GPU runs at ~0.7–0.9 ms/frame (vs 1.3–1.7 ms with VSync), revealing the **true GPU throughput** is ~2× higher than the VSync-limited rate. The CPU also scales up (~2× faster frames) since it's no longer waiting on GPU fence waits.

---

## Raw Benchmark Output (Release, VSync Off — Run 1)

```
phase,sec,fps,frame_ms,phys_ms,mesh_cpu_ms,upload_cpu_ms,draw_submit_ms,gpu_frame_ms,gpu_samples,upload_bytes,mesh_vertices,mesh_indices,mesh_jobs,staging_growths,draws,tris,bodies,meshes,chunkvis
spin,1.0,896.0,0.057,0.004,0.000,0.000,0.009,0.802,893,0,0,0,0,0,98,7506,0,381,22
spin,2.0,884.0,0.072,0.005,0.000,0.000,0.011,0.793,884,0,0,0,0,0,168,16354,0,381,23
spin,3.0,775.0,0.072,0.006,0.000,0.000,0.012,0.942,775,0,0,0,0,0,162,11366,0,381,26
bench:percentiles,spin,n=2555,window=2555,p50_ms=0.054,p95_ms=0.139,p99_ms=0.231,gpu_n=2552,gpu_p50_ms=0.843,gpu_p95_ms=1.043,gpu_p99_ms=1.057
still,4.0,824.0,0.082,0.004,0.000,0.000,0.013,0.871,824,0,0,0,0,0,162,11366,0,381,26
still,5.0,829.0,0.059,0.004,0.000,0.000,0.010,0.873,829,0,0,0,0,0,162,11366,0,381,26
still,6.0,830.0,0.071,0.004,0.000,0.000,0.011,0.873,830,0,0,0,0,0,162,11366,0,381,26
bench:percentiles,still,n=2484,window=2484,p50_ms=0.056,p95_ms=0.142,p99_ms=0.215,gpu_n=2484,gpu_p50_ms=0.872,gpu_p95_ms=0.877,gpu_p99_ms=0.882
move,7.0,802.0,0.051,0.003,0.000,0.000,0.008,0.918,802,0,0,0,0,0,133,11520,0,381,19
move,8.0,802.0,0.065,0.005,0.000,0.000,0.009,0.859,802,0,0,0,0,0,113,9750,0,381,18
move,9.0,881.0,0.079,0.005,0.000,0.000,0.011,0.769,881,0,0,0,0,0,107,8522,0,381,20
bench:percentiles,move,n=2485,window=2485,p50_ms=0.051,p95_ms=0.136,p99_ms=0.210,gpu_n=2485,gpu_p50_ms=0.839,gpu_p95_ms=0.936,gpu_p99_ms=0.943
edit,10.0,939.0,0.082,0.005,0.052,0.003,0.008,0.733,939,1140000,30000,45000,55,1,50,3900,0,381,8
edit,11.0,975.0,0.071,0.004,0.069,0.004,0.005,0.689,975,2519856,66312,99468,119,0,36,2826,0,381,6
edit,12.0,1013.0,0.059,0.004,0.058,0.004,0.004,0.646,1013,2617440,68880,103320,123,0,30,2352,0,381,4
bench:percentiles,edit,n=2926,window=2926,p50_ms=0.043,p95_ms=0.172,p99_ms=0.338,gpu_n=2926,gpu_p50_ms=0.688,gpu_p95_ms=0.739,gpu_p99_ms=0.741
bench: done (12.0 s)
```

---

## Raw Benchmark Output (Release, VSync Off — Run 2)

```
phase,sec,fps,frame_ms,phys_ms,mesh_cpu_ms,upload_cpu_ms,draw_submit_ms,gpu_frame_ms,gpu_samples,upload_bytes,mesh_vertices,mesh_indices,mesh_jobs,staging_growths,draws,tris,bodies,meshes,chunkvis
spin,1.0,866.0,0.047,0.003,0.000,0.000,0.008,0.817,863,0,0,0,0,0,98,7506,0,381,22
spin,2.0,888.0,0.042,0.002,0.000,0.000,0.007,0.798,888,0,0,0,0,0,168,16354,0,381,23
spin,3.0,790.0,0.046,0.003,0.000,0.000,0.008,0.940,790,0,0,0,0,0,162,11366,0,381,26
bench:percentiles,spin,n=2544,window=2544,p50_ms=0.040,p95_ms=0.063,p99_ms=0.154,gpu_n=2541,gpu_p50_ms=0.847,gpu_p95_ms=1.042,gpu_p99_ms=1.058
still,4.0,832.0,0.042,0.002,0.000,0.000,0.007,0.872,832,0,0,0,0,0,162,11366,0,381,26
still,5.0,827.0,0.042,0.002,0.000,0.000,0.007,0.874,827,0,0,0,0,0,162,11366,0,381,26
still,6.0,827.0,0.042,0.002,0.000,0.000,0.007,0.874,827,0,0,0,0,0,162,11366,0,381,26
bench:percentiles,still,n=2486,window=2486,p50_ms=0.040,p95_ms=0.050,p99_ms=0.062,gpu_n=2486,gpu_p50_ms=0.873,gpu_p95_ms=0.877,gpu_p99_ms=0.880
move,7.0,803.0,0.042,0.003,0.000,0.000,0.007,0.918,803,0,0,0,0,0,133,11520,0,381,19
move,8.0,846.0,0.044,0.003,0.000,0.000,0.006,0.858,846,0,0,0,0,0,113,9750,0,381,18
move,9.0,936.0,0.046,0.003,0.000,0.000,0.007,0.768,936,0,0,0,0,0,107,8522,0,381,20
bench:percentiles,move,n=2586,window=2586,p50_ms=0.040,p95_ms=0.059,p99_ms=0.126,gpu_n=2586,gpu_p50_ms=0.835,gpu_p95_ms=0.935,gpu_p99_ms=0.943
edit,10.0,996.0,0.068,0.006,0.034,0.002,0.007,0.733,996,1243664,32728,49092,60,1,50,3896,0,381,8
edit,11.0,1017.0,0.086,0.006,0.083,0.005,0.006,0.690,1017,2626256,69112,103668,124,0,36,2826,0,381,6
edit,12.0,1030.0,0.075,0.005,0.070,0.004,0.005,0.646,1030,2660000,70000,105000,125,0,30,2352,0,381,4
bench:percentiles,edit,n=3042,window=3042,p50_ms=0.049,p95_ms=0.187,p99_ms=0.361,gpu_n=3042,gpu_p50_ms=0.690,gpu_p95_ms=0.739,gpu_p99_ms=0.740
bench: done (12.0 s)
```

---

## Build Information

- **CMake Presets**: `debug` (MSVC `/Od`), `release` (MSVC `/O2`)
- **Tests**: 2029 debug / 2003 release tests passing (6-8 GPU/external tests Not Run)
- **Recent commits on branch**:
  - `a3d2b66ba` - latest from remote
  - `0d5f23b06` - perf: include percentile refresh in frame timing
  - `cd39b6e67` - perf: recycle per-chunk async mesh buffers