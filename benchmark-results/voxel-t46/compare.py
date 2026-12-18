import json
from pathlib import Path

root = Path(__file__).resolve().parents[1]
out = root / "voxel-t46"


def load(path):
    return json.loads(path.read_text(encoding="utf-8"))["medians"]


groups = [
    ("terrain standard", load(root / "voxel-t45/summary.json"),
     load(out / "pointer-terrain-auto-summary.json")),
    ("sealed standard auto vs off", load(out / "pointer-sealed-off-summary.json"),
     load(out / "pointer-sealed-auto-summary.json")),
    ("terrain settled", load(root / "voxel-t45/settled-512-summary.json"),
     load(out / "pointer-settled-terrain-auto-summary.json")),
    ("sealed settled auto vs off", load(out / "pointer-settled-sealed-off-summary.json"),
     load(out / "pointer-settled-sealed-auto-summary.json")),
]
for name, before, after in groups:
    print(f"\n{name}")
    print("distance | metric | p95 before | p95 after | p95 delta | p99 delta")
    for distance in sorted(after, key=int):
        for metric in ("update", "wall", "gpu"):
            b95 = before[distance][f"{metric}_p95_ms"]
            a95 = after[distance][f"{metric}_p95_ms"]
            b99 = before[distance][f"{metric}_p99_ms"]
            a99 = after[distance][f"{metric}_p99_ms"]
            print(f"{distance} | {metric} | {b95:.3f} | {a95:.3f} | "
                  f"{(a95 / b95 - 1) * 100:+.2f}% | {(a99 / b99 - 1) * 100:+.2f}%")
