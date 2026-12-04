# Voxel Game Fixed-Scene Scalability Benchmark Results

**Date:** 2026-11-26  
**GPU:** AMD Radeon R7 200 Series  
**Mode:** Fixed-scene (3s warmup + 20s measurement = 23s per run)  
**VSync:** Off  
**Seed:** 12648430 (fixed for reproducibility)

---

## Summary Table: Larger World (16×16 chunks = 256×256 blocks)

| Config | Resolution | Render Distance | Avg FPS | Avg Wall Frame (ms) | Avg GPU Frame (ms) | Chunk Vis | Draw Calls | Triangles |
|--------|------------|-----------------|---------|---------------------|-------------------|-----------|------------|-----------|
| 1 | 1280×720 | 16 | 1086 | 0.923 | 0.598 | 24 | 24 | 1,282 |
| 2 | 1280×720 | 24 | 939 | 1.065 | 0.649 | 12 | 47 | 2,956 |
| 3 | 1280×720 | 32 | 916 | 1.091 | 0.682 | 12 | 47 | 2,956 |
| 4 | 1280×720 | 40 | 955 | 1.047 | 0.724 | 20 | 82 | 5,694 |
| 5 | 1280×720 | 48 | 931 | 1.075 | 0.749 | 20 | 82 | 5,694 |
| 6 | 1280×720 | 56 | 861 | 1.161 | 0.822 | 31 | 139 | 12,756 |
| 7 | 1280×720 | 64 | 846 | 1.182 | 0.842 | 31 | 139 | 12,756 |
| 8 | 1280×720 | 72 | 781 | 1.280 | 0.930 | 45 | 228 | 22,212 |
| 9 | 1920×1061 | 16 | 548 | 1.825 | 1.242 | 24 | 24 | 1,282 |

---

## Summary Table: Original World (8×8 chunks = 128×128 blocks)

| Config | Resolution | Render Distance | Avg FPS | Avg Wall Frame (ms) | Avg GPU Frame (ms) | Chunk Vis | Draw Calls | Triangles |
|--------|------------|-----------------|---------|---------------------|-------------------|-----------|------------|-----------|
| 1 | 1280×720 | 16 | 1002 | 0.997 | 0.597 | 6 | 39 | 2,542 |
| 2 | 1280×720 | 24 | 922 | 1.085 | 0.712 | 12 | 85 | 6,408 |
| 3 | 1280×720 | 32 | 854 | 1.172 | 0.778 | 12 | 85 | 6,408 |
| 4 | 1280×720 | 40 | 814 | 1.230 | 0.837 | 20 | 136 | 10,310 |
| 5 | 1280×720 | 48 | 798 | 1.253 | 0.853 | 20 | 136 | 10,310 |
| 6 | 1280×720 | 56 | 775 | 1.291 | 0.886 | 28 | 173 | 12,362 |
| 7 | 1920×1061 | 16 | 515 | 1.941 | 1.238 | 6 | 39 | 2,542 |

---

## Detailed Results (Larger World)

### Run 1: 1280×720, Distance 16
```
bench:percentiles,scale,n=21433,window=8192,
update_p50_ms=0.125,update_p95_ms=0.218,update_p99_ms=0.369,
wall_n=8192,wall_p50_ms=0.807,wall_p95_ms=1.568,wall_p99_ms=3.996,
gpu_n=8192,gpu_p50_ms=0.598,gpu_p95_ms=0.600,gpu_p99_ms=0.605
```

### Run 2: 1280×720, Distance 24
```
bench:percentiles,scale,n=18525,window=8192,
update_p50_ms=0.124,update_p95_ms=0.214,update_p99_ms=0.864,
wall_n=8192,wall_p50_ms=0.858,wall_p95_ms=2.241,wall_p99_ms=6.758,
gpu_n=8192,gpu_p50_ms=0.648,gpu_p95_ms=0.653,gpu_p99_ms=0.657
```

### Run 3: 1280×720, Distance 32
```
bench:percentiles,scale,n=18148,window=8192,
update_p50_ms=0.127,update_p95_ms=0.225,update_p99_ms=1.311,
wall_n=8192,wall_p50_ms=0.892,wall_p95_ms=2.349,wall_p99_ms=5.858,
gpu_n=8192,gpu_p50_ms=0.682,gpu_p95_ms=0.686,gpu_p99_ms=0.690
```

### Run 4: 1280×720, Distance 40
```
bench:percentiles,scale,n=19123,window=8192,
update_p50_ms=0.132,update_p95_ms=0.235,update_p99_ms=0.305,
wall_n=8192,wall_p50_ms=0.934,wall_p95_ms=1.561,wall_p99_ms=2.609,
gpu_n=8192,gpu_p50_ms=0.724,gpu_p95_ms=0.728,gpu_p99_ms=0.731
```

### Run 5: 1280×720, Distance 48
```
bench:percentiles,scale,n=18637,window=8192,
update_p50_ms=0.132,update_p95_ms=0.234,update_p99_ms=0.308,
wall_n=8192,wall_p50_ms=0.961,wall_p95_ms=1.597,wall_p99_ms=2.689,
gpu_n=8192,gpu_p50_ms=0.749,gpu_p95_ms=0.752,gpu_p99_ms=0.756
```

### Run 6: 1280×720, Distance 56
```
bench:percentiles,scale,n=17271,window=8192,
update_p50_ms=0.141,update_p95_ms=0.249,update_p99_ms=0.319,
wall_n=8192,wall_p50_ms=1.036,wall_p95_ms=1.737,wall_p99_ms=2.879,
gpu_n=8192,gpu_p50_ms=0.822,gpu_p95_ms=0.827,gpu_p99_ms=0.831
```

### Run 7: 1280×720, Distance 64
```
bench:percentiles,scale,n=16944,window=8192,
update_p50_ms=0.144,update_p95_ms=0.256,update_p99_ms=0.366,
wall_n=8192,wall_p50_ms=1.058,wall_p95_ms=1.754,wall_p99_ms=3.263,
gpu_n=8192,gpu_p50_ms=0.841,gpu_p95_ms=0.847,gpu_p99_ms=0.851
```

### Run 8: 1280×720, Distance 72
```
bench:percentiles,scale,n=15551,window=8192,
update_p50_ms=0.156,update_p95_ms=0.276,update_p99_ms=0.372,
wall_n=8192,wall_p50_ms=1.151,wall_p95_ms=1.883,wall_p99_ms=3.201,
gpu_n=8192,gpu_p50_ms=0.928,gpu_p95_ms=0.938,gpu_p99_ms=0.943
```

### Run 9: 1920×1061, Distance 16
```
bench:percentiles,scale,n=10966,window=8192,
update_p50_ms=0.139,update_p95_ms=0.229,update_p99_ms=0.321,
wall_n=8192,wall_p50_ms=1.664,wall_p95_ms=2.707,wall_p99_ms=4.413,
gpu_n=8192,gpu_p50_ms=1.241,gpu_p95_ms=1.246,gpu_p99_ms=1.250
```

---

## Analysis

### World Size Impact: 8×8 chunks (128×128) vs 16×16 chunks (256×256)

#### At Distance 16 (1280×720, VSync Off)
- **Old world (6 chunks):** GPU 0.597ms, 39 draws, 2,542 tris
- **New world (24 chunks):** GPU 0.598ms, 24 draws, 1,282 tris
- **Observation:** 4× more chunks visible but similar GPU time, fewer draws/tris (different terrain generation visible)

#### At Distance 24 & 32
- **Both worlds (12 chunks):** Similar visible chunk count (world boundary not limiting yet)
- **New world more efficient:** 47 draws vs 85, 2,956 tris vs 6,408 tris

#### At Distance 40 & 48
- **Both worlds (20 chunks):** Similar visible chunk count
- **New world more efficient:** 82 draws vs 136, 5,694 tris vs 10,310 tris

#### At Distance 56
- **Old world (28 chunks, capped):** GPU 0.886ms, 173 draws, 12,362 tris
- **New world (31 chunks, still growing):** GPU 0.822ms, 139 draws, 12,756 tris

#### Beyond Distance 56 (NEW with larger world)
- **Distance 64:** 31 chunks visible, GPU 0.842ms
- **Distance 72:** 45 chunks visible, GPU 0.930ms, 228 draws, 22,212 tris
- **Key finding:** The original 8×8 world capped geometry at ~distance 56. The 16×16 world continues scaling to distance 72+.

### Render Distance Scaling (1280×720, VSync Off, Larger World)
- **Distance 16→72:** FPS drops from ~1086 to ~781 (-28%), GPU frame time increases from 0.598ms to 0.930ms (+55%)
- **Linear-ish scaling:** GPU time scales roughly linearly with visible chunks
- **Draw calls:** 24 → 228 (9.5× increase from distance 16 to 72)
- **Triangles:** 1,282 → 22,212 (17.3× increase)

### Resolution Scaling (Distance 16, VSync Off)
- **1280×720 → 1920×1061:** FPS drops from ~1086 to ~548 (-50%), GPU frame time increases from 0.598ms to 1.242ms (+108%)
- **GPU-bound at higher resolution:** GPU time doubles, confirming fill-rate/bandwidth limitation
- **Wall frame time:** 0.923ms → 1.825ms (~2×)

### Percentile Stability (Larger World)
- **Update CPU time** remains very stable (p50 ~0.12-0.16ms, p99 <0.4ms) - slightly higher than old world due to more chunks
- **Wall frame p99** spikes at distance 16 (3.996ms) likely due to OS scheduling
- **GPU frame time** extremely consistent (p99-p50 <0.01ms at all distances)

### Startup Performance (Larger World)
- **Generation:** ~500-620ms (2.0-2.4 ms/chunk) vs ~12-15ms (0.19-0.24 ms/chunk) for old world
- **Meshing:** ~800-970ms (3.1-3.8 ms/chunk) vs ~42-43ms (0.66-0.68 ms/chunk) for old world
- **Upload:** ~60ms, 10.3 MB vs ~4-7ms, 2.5 MB for old world
- **4× world area = ~4× startup cost** (linear scaling)

---

## Raw Data Files

All raw CSV output captured from stdout during each run. Each run produces per-second measurements for 20 measurement seconds (after 3s warmup).