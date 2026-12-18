#!/usr/bin/env python3
"""Summarize capture_scale.ps1 output without reading rendered images."""

import argparse
import csv
import json
import re
import statistics
from pathlib import Path


STARTUP = re.compile(
    r"startup generation ([0-9.]+) ms .*?; CPU meshing ([0-9.]+) ms .*?; "
    r"CPU upload ([0-9.]+) ms, ([0-9]+) bytes"
)
READY = re.compile(r"ready: ([0-9]+)x([0-9]+)")


def fields(line, prefix):
    result = {}
    for item in line[len(prefix):].strip().split(","):
        key, value = item.split("=", 1)
        result[key] = value
    return result


def number(value):
    value = float(value)
    return int(value) if value.is_integer() else value


def read_run(run_dir):
    log_path = run_dir / "scale.log"
    lines = log_path.read_text(encoding="utf-8").splitlines()
    rows = []
    config = None
    launch = None
    percentiles = None
    startup = None
    ready = None
    for line in lines:
        if line.startswith("scale,"):
            values = next(csv.reader([line]))
            rows.append({
                "sec": float(values[1]),
                "fps": int(float(values[2])),
                "update": float(values[3]),
                "wall": float(values[4]),
                "physics": float(values[5]),
                "mesh": float(values[6]),
                "upload": float(values[7]),
                "draw": float(values[8]),
                "gpu": float(values[9]),
                "gpu_samples": int(values[10]),
                "upload_bytes": int(values[11]),
                "vertices": int(values[12]),
                "indices": int(values[13]),
                "mesh_jobs": int(values[14]),
                "growths": int(values[15]),
                "draws": int(values[16]),
                "tris": int(values[17]),
                "meshes": int(values[19]),
                "chunkvis": int(values[20]),
                # T4.5 and earlier rows end at chunkvis: they predate
                # occlusion and therefore have the disabled/no-cull answer.
                "occlusion_status": int(values[21]) if len(values) > 23 else 4,
                "occlusion_visited": int(values[22]) if len(values) > 23 else 0,
                "occlusion_culled": int(values[23]) if len(values) > 23 else 0,
            })
        elif line.startswith("bench:config,"):
            config = fields(line, "bench:config,")
        elif line.startswith("bench:launch,"):
            launch = fields(line, "bench:launch,")
        elif line.startswith("bench:percentiles,scale,"):
            percentiles = fields(line, "bench:percentiles,scale,")
        elif match := STARTUP.search(line):
            startup = match.groups()
        elif match := READY.search(line):
            ready = match.groups()
    if not rows or config is None or launch is None or percentiles is None or startup is None:
        raise ValueError(f"incomplete scale capture: {log_path}")
    if not any(line.startswith("bench: done ") for line in lines):
        raise ValueError(f"scale capture has no completion marker: {log_path}")

    memory_rows = list(csv.DictReader(
        (run_dir / "memory.csv").read_text(encoding="utf-8-sig").splitlines()
    ))
    if not memory_rows:
        raise ValueError(f"scale capture has no memory samples: {run_dir}")

    frames = sum(row["fps"] for row in rows)

    def weighted_mean(key):
        return sum(row[key] * row["fps"] for row in rows) / frames

    tail = rows[-5:]
    steady = (
        all(row["mesh_jobs"] == 0 and row["upload_bytes"] == 0 for row in tail)
        and len({(row["draws"], row["tris"], row["meshes"], row["chunkvis"])
                 for row in tail}) == 1
    )
    tail_frames = sum(row["fps"] for row in tail)

    def tail_mean(key):
        return sum(row[key] * row["fps"] for row in tail) / tail_frames

    result = {
        "distance": int(run_dir.parent.name.removeprefix("distance-")),
        "run": int(run_dir.name.removeprefix("run-")),
        "seed": int(config["seed"]),
        "render_distance": number(config["render_distance"]),
        "requested_width": int(launch["width"]),
        "requested_height": int(launch["height"]),
        "actual_width": int(ready[0]) if ready else None,
        "actual_height": int(ready[1]) if ready else None,
        "warmup_seconds": number(config["warmup_s"]),
        "total_seconds": number(config["total_s"]),
        "shadow_mode": config["shadow_mode"],
        "occlusion": config.get("occlusion", "off"),
        "scene": config.get("scene", "terrain"),
        "startup_generation_ms": float(startup[0]),
        "startup_mesh_ms": float(startup[1]),
        "startup_upload_ms": float(startup[2]),
        "startup_upload_bytes": int(startup[3]),
        "frames": int(percentiles["n"]),
        "mean_update_ms": weighted_mean("update"),
        "mean_wall_ms": weighted_mean("wall"),
        "mean_physics_ms": weighted_mean("physics"),
        "mean_worker_mesh_ms_per_frame": weighted_mean("mesh"),
        "mean_upload_ms_per_frame": weighted_mean("upload"),
        "mean_draw_submit_ms": weighted_mean("draw"),
        "mean_gpu_ms": (
            sum(row["gpu"] * row["gpu_samples"] for row in rows)
            / sum(row["gpu_samples"] for row in rows)
        ),
        "tail_mean_update_ms": tail_mean("update"),
        "tail_mean_wall_ms": tail_mean("wall"),
        "tail_mean_upload_ms_per_frame": tail_mean("upload"),
        "tail_mean_draw_submit_ms": tail_mean("draw"),
        "tail_mean_gpu_ms": (
            sum(row["gpu"] * row["gpu_samples"] for row in tail)
            / sum(row["gpu_samples"] for row in tail)
        ),
        "tail_upload_bytes": sum(row["upload_bytes"] for row in tail),
        "tail_mesh_jobs": sum(row["mesh_jobs"] for row in tail),
        "measured_upload_bytes": sum(row["upload_bytes"] for row in rows),
        "measured_vertices": sum(row["vertices"] for row in rows),
        "measured_indices": sum(row["indices"] for row in rows),
        "measured_mesh_jobs": sum(row["mesh_jobs"] for row in rows),
        "measured_staging_growths": sum(row["growths"] for row in rows),
        "last_draws": rows[-1]["draws"],
        "last_triangles": rows[-1]["tris"],
        "last_mesh_records": rows[-1]["meshes"],
        "last_visible_sections": rows[-1]["chunkvis"],
        "last_occlusion_status": rows[-1]["occlusion_status"],
        "last_occlusion_visited": rows[-1]["occlusion_visited"],
        "last_occlusion_culled": rows[-1]["occlusion_culled"],
        "min_draws": min(row["draws"] for row in rows),
        "max_draws": max(row["draws"] for row in rows),
        "peak_working_set_bytes": max(int(row["working_set_bytes"])
                                      for row in memory_rows),
        "peak_private_bytes": max(int(row["private_bytes"])
                                  for row in memory_rows),
        "final_working_set_bytes": int(memory_rows[-1]["working_set_bytes"]),
        "final_private_bytes": int(memory_rows[-1]["private_bytes"]),
        "steady_last_five_seconds": steady,
    }
    for key, value in percentiles.items():
        if key.endswith("_ms") or key in ("n", "window", "wall_n", "gpu_n"):
            result[key] = number(value)
    stderr = (run_dir / "scale.stderr.log").read_text(encoding="utf-8")
    result["stderr_error_lines"] = [
        line for line in stderr.splitlines()
        if "[ERROR" in line or "VK_ERROR" in line or "DEVICE_LOST" in line
    ]
    return result


def summarize(captures):
    groups = {}
    for capture in captures:
        groups.setdefault(capture["distance"], []).append(capture)
    result = {}
    ignored = {"distance", "run", "stderr_error_lines", "steady_last_five_seconds"}
    for distance, runs in sorted(groups.items()):
        entry = {
            "runs": len(runs),
            "all_steady_last_five_seconds": all(
                run["steady_last_five_seconds"] for run in runs
            ),
            "stderr_error_lines": sum(
                (run["stderr_error_lines"] for run in runs), []
            ),
        }
        for key in runs[0]:
            if key in ignored:
                continue
            values = [run[key] for run in runs]
            if all(isinstance(value, (int, float)) for value in values):
                entry[key] = statistics.median(values)
                if key.endswith(("_p95_ms", "_p99_ms")):
                    entry[key + "_min"] = min(values)
                    entry[key + "_max"] = max(values)
            elif all(value == values[0] for value in values):
                entry[key] = values[0]
        result[str(distance)] = entry
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("capture_root", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    captures = [
        read_run(run_dir)
        for run_dir in sorted(args.capture_root.glob("distance-*/run-*"))
        if (run_dir / "scale.log").is_file()
    ]
    if not captures:
        raise SystemExit(f"no captures found under {args.capture_root}")
    document = {
        "format": "voxel-scale-summary-v1",
        "captures": captures,
        "medians": summarize(captures),
    }
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(document, indent=2) + "\n", encoding="utf-8")
    for distance, summary in document["medians"].items():
        print(
            f"distance {distance}: runs={summary['runs']} "
            f"steady={summary['all_steady_last_five_seconds']} "
            f"draws={summary['last_draws']} tris={summary['last_triangles']} "
            f"update_p95={summary['update_p95_ms']:.3f} ms "
            f"gpu_p95={summary['gpu_p95_ms']:.3f} ms "
            f"peak_private={summary['peak_private_bytes'] / 1048576:.1f} MiB"
        )


if __name__ == "__main__":
    main()
