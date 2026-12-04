# Voxel Game Shadow-Cost Benchmark Results

**Date:** 2026-11-26  
**GPU:** AMD Radeon R7 200 Series  
**Mode:** Fixed-scene (3s warmup + 20s measurement = 23s per run)  
**Resolution:** 1280×720  
**Render Distance:** 40 blocks  
**VSync:** Off  
**Seed:** 12648430 (fixed for reproducibility)  
**World Size:** 16×16 chunks = 256×256 blocks  

---

## Summary Table

| Shadow Mode | Avg FPS | Avg GPU Frame (ms) | GPU p50 (ms) | GPU p95 (ms) | GPU p99 (ms) | Wall Frame (ms) | Draw Calls | Triangles | Chunks Vis |
|-------------|---------|-------------------|--------------|--------------|--------------|-----------------|------------|-----------|------------|
| **off** | 945 | 0.724 | 0.723 | 0.726 | 0.731 | 1.058 | 82 | 5,694 | 20 |
| **no-receive** | 542 | 1.480 | 1.479 | 1.486 | 1.489 | 1.843 | 82 | 5,694 | 20 |
| **full** | 392 | 2.137 | 2.136 | 2.144 | 2.147 | 2.500 | 82 | 5,694 | 20 |

---

## Detailed Results

### Run 1: Shadow Mode = "off" (No shadow map, no PCF)
```
bench:config,mode=scale,seed=12648430,render_distance=40.0,width=0,height=0,warmup_s=3.0,total_s=23.0,shadow_mode=off
...
bench:percentiles,scale,n=18741,window=8192,
update_p50_ms=0.132,update_p95_ms=0.310,update_p99_ms=0.439,
wall_n=8192,wall_p50_ms=1.000,wall_p95_ms=1.633,wall_p99_ms=2.441,
gpu_n=8192,gpu_p50_ms=0.723,gpu_p95_ms=0.726,gpu_p99_ms=0.731
```

### Run 2: Shadow Mode = "no-receive" (Shadow map rendered, no PCF filtering)
```
bench:config,mode=scale,seed=12648430,render_distance=40.0,width=0,height=0,warmup_s=3.0,total_s=23.0,shadow_mode=no-receive
...
bench:percentiles,scale,n=10860,window=8192,
update_p50_ms=0.122,update_p95_ms=0.144,update_p99_ms=0.184,
wall_n=8192,wall_p50_ms=1.836,wall_p95_ms=2.000,wall_p99_ms=2.089,
gpu_n=8192,gpu_p50_ms=1.479,gpu_p95_ms=1.486,gpu_p99_ms=1.489
```

### Run 3: Shadow Mode = "full" (Shadow map + 3×3 PCF)
```
bench:config,mode=scale,seed=12648430,render_distance=40.0,width=0,height=0,warmup_s=3.0,total_s=23.0,shadow_mode=full
...
bench:percentiles,scale,n=7776,window=7776,
update_p50_ms=0.157,update_p95_ms=0.427,update_p99_ms=0.891,
wall_n=7776,wall_p50_ms=2.416,wall_p95_ms=4.174,wall_p99_ms=6.939,
gpu_n=7776,gpu_p50_ms=2.136,gpu_p95_ms=2.144,gpu_p99_ms=2.147
```

---

## Analysis

### Shadow Cost Breakdown

| Transition | GPU Time Delta | Multiplier | Interpretation |
|------------|----------------|------------|----------------|
| **off → no-receive** | +0.756 ms | **2.04×** | Cost of rendering the shadow map depth pass (light-space depth render) |
| **no-receive → full** | +0.657 ms | **1.44×** | Cost of 3×3 PCF filtering in fragment shader |
| **off → full** | +1.413 ms | **2.95×** | Total shadow mapping cost (depth pass + PCF) |

### Key Findings

1. **Shadow map depth pass cost: ~0.76 ms** (104% increase over baseline)
   - Rendering the scene from the light's perspective adds a full extra geometry pass
   - This is the dominant cost of shadow mapping on this GPU

2. **PCF filtering cost: ~0.66 ms** (44% increase over depth-only)
   - 3×3 PCF (9 texture samples per fragment) adds significant fragment shader work
   - The cost is relatively stable (p99-p50 < 0.01ms) indicating consistent workload

3. **Total shadow cost: ~1.41 ms** (2.95× baseline)
   - On this GPU (AMD Radeon R7 200 Series), enabling full shadows nearly triples GPU frame time
   - At 40-block render distance with 20 visible chunks and 5,694 triangles

4. **GPU timing consistency is excellent**
   - All three modes show extremely tight percentile spreads (p99-p50 < 0.01ms for GPU)
   - The benchmark's fixed-scene mode produces highly reproducible measurements

5. **CPU time remains negligible**
   - Update CPU time: p50 ~0.12-0.16ms across all modes
   - No measurable CPU overhead from shadow mode changes

### Percentile Stability

| Mode | GPU p50 | GPU p95 | GPU p99 | Spread (p99-p50) |
|------|---------|---------|---------|------------------|
| off | 0.723 | 0.726 | 0.731 | **0.008 ms** |
| no-receive | 1.479 | 1.486 | 1.489 | **0.010 ms** |
| full | 2.136 | 2.144 | 2.147 | **0.011 ms** |

All modes show sub-0.02ms spread, confirming the fixed-scene benchmark produces highly deterministic GPU measurements.

---

## Implementation Notes

The shadow modes are controlled via `WS_VOXEL_BENCH_SHADOW_MODE`:
- **"off"**: `cast=false, receive=false` - No shadow map, no PCF (game default)
- **"no-receive"**: `cast=true, receive=false` - Shadow map rendered, PCF skipped
- **"full"**: `cast=true, receive=true` - Shadow map + 3×3 PCF filtering

In `renderer.cpp`:
- `begin_scene()` sets `light.cast_shadows = cast_shadows` (controls depth pass)
- `draw_world()` sets `material.casts_shadow` and `material.receives_shadow` per draw call
- Foliage (leaves) explicitly disables `casts_shadow` to avoid solid leaf-card shadows

---

## Raw Data

All raw CSV output captured from stdout during each run. Each run produces per-second measurements for 20 measurement seconds (after 3s warmup).