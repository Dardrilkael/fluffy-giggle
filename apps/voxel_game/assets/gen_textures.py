#!/usr/bin/env python3
"""apps/voxel_game - gen_textures.py: the ORIGINAL block-texture set.

Generates every block tile from scratch with deterministic procedural
pixel art - no third-party or other-game assets anywhere. Output: 64x64
PNGs into apps/voxel_game/assets/textures/, one per tile named exactly as
apps/voxel_game/assets/atlas_manifest.json references them.

Deterministic: same script run, same bytes (fixed seeds per tile; no
clock, no os randomness). Regenerating is idempotent.

Style: chunky 4-pixel grain (16x16 logical pixels scaled x4) so every
tile reads as deliberate pixel art, with per-tile palettes, speckle
fields, strata, spots and cut-outs. Leaves and glass carry alpha for the
cutout/no-depth-write passes.

Usage:
  python3 apps/voxel_game/assets/gen_textures.py            # regenerate
  python3 apps/voxel_game/assets/gen_textures.py --check    # staleness
"""
import os
import sys

from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "textures")

PXS = 64     # output pixels per tile
GRAIN = 4    # logical pixel size: 16 x 16 art pixels, scaled x4
N = PXS // GRAIN  # logical grid resolution


def _hash01(x, y, seed):
    """A stable per-cell value in [0, 1): integer mixing, no floats."""
    h = (x * 374761393 + y * 668265263 + seed * 2147483647) & 0xFFFFFFFF
    h = ((h ^ (h >> 13)) * 1274126177) & 0xFFFFFFFF
    return ((h ^ (h >> 16)) & 0xFFFFFFFF) / 4294967296.0


def _smooth01(x, y, seed):
    """Bilinear-smoothed hash noise over the logical grid."""
    x0, y0 = int(x), int(y)
    fx, fy = x - x0, y - y0
    fx = fx * fx * (3 - 2 * fx)
    fy = fy * fy * (3 - 2 * fy)
    n00 = _hash01(x0, y0, seed)
    n10 = _hash01(x0 + 1, y0, seed)
    n01 = _hash01(x0, y0 + 1, seed)
    n11 = _hash01(x0 + 1, y0 + 1, seed)
    top = n00 + (n10 - n00) * fx
    bot = n01 + (n11 - n01) * fx
    return top + (bot - top) * fy


def _tile(fn):
    """Run fn over the logical grid, upscale xGRAIN, return the Image."""
    img = Image.new("RGBA", (PXS, PXS), (0, 0, 0, 0))
    px = img.load()
    for ly in range(N):
        for lx in range(N):
            r, g, b, a = fn(lx, ly)
            for dy in range(GRAIN):
                for dx in range(GRAIN):
                    px[lx * GRAIN + dx, ly * GRAIN + dy] = (r, g, b, a)
    return img


def _shade(color, amount):
    """Darken (amount<0) or lighten (amount>0) an RGB triple."""
    r, g, b = color[:3]
    if amount < 0:
        k = 1.0 + amount
        return (int(r * k), int(g * k), int(b * k))
    return (int(r + (255 - r) * amount), int(g + (255 - g) * amount),
            int(b + (255 - b) * amount))


def _speckled(base, seed, spread=0.22, blotch=1.0):
    """A noisy field of base-color shading, optionally blobby."""
    def fn(x, y):
        n = _smooth01(x * 0.5, y * 0.5, seed) * 0.65 + \
            _hash01(x, y, seed + 7) * 0.35
        n = (n - 0.5) * 2.0 * spread * blotch
        return _shade(base, n) + (255,)
    return fn


# --- the tile painters -------------------------------------------------------


def dirt(seed):
    return _speckled((134, 96, 67), seed, spread=0.26)


def grass_top(seed):
    def fn(x, y):
        n = _smooth01(x * 0.5, y * 0.5, seed)
        if _hash01(x, y, seed + 11) > 0.90:      # dry blade specks
            return (158, 176, 96, 255)
        base = (110, 152, 68) if n > 0.55 else (96, 138, 58)
        return _shade(base, (n - 0.5) * 0.24) + (255,)
    return fn


def grass_side(seed):
    dirt_fn = dirt(seed + 1)

    def fn(x, y):
        edge = 3 + int(_smooth01(x * 0.7, 0.0, seed) * 2.5)  # ragged rim
        if y < edge:
            return grass_top(seed)(x, y)
        if y == edge and _hash01(x, 1, seed + 5) > 0.45:    # hanging blades
            return grass_top(seed)(x, y)
        return dirt_fn(x, y)
    return fn


def stone(seed):
    def fn(x, y):
        n = _smooth01(x * 0.45, y * 0.45, seed) * 0.7 + \
            _hash01(x, y, seed + 3) * 0.3
        base = (128, 128, 132) if n > 0.5 else (112, 112, 117)
        # A hairline crack network.
        crack = _smooth01(x * 0.9, y * 0.9, seed + 9)
        if 0.49 < crack < 0.505:
            base = _shade(base, -0.3)
        jitter = (_hash01(x, y, seed + 13) - 0.5) * 0.14
        return _shade(base, (n - 0.5) * 0.2 + jitter) + (255,)
    return fn


def log_top(seed):
    def fn(x, y):
        cx, cy = (N - 1) / 2.0, (N - 1) / 2.0
        d = ((x - cx) ** 2 + (y - cy) ** 2) ** 0.5
        ring = int(d) % 2 == 0
        base = (176, 140, 92) if ring else (150, 114, 70)
        if d < 1.6:                                   # heartwood core
            base = (140, 104, 62)
        return _shade(base, (_hash01(x, y, seed) - 0.5) * 0.12) + (255,)
    return fn


def log_side(seed):
    def fn(x, y):
        stripe = _smooth01(x * 0.8, y * 0.15, seed)
        base = (124, 92, 58) if stripe > 0.52 else (104, 76, 46)
        if _hash01(x, y, seed + 4) > 0.93:            # knots
            base = (82, 58, 34)
        return _shade(base, (stripe - 0.5) * 0.18) + (255,)
    return fn


def sand(seed):
    return _speckled((218, 200, 156), seed, spread=0.14)


def red_sand_fn(seed):
    return _speckled((196, 110, 62), seed, spread=0.16)


def water(seed):
    def fn(x, y):
        wave = _smooth01(x * 0.35, y * 0.9, seed)
        base = (52, 96, 168) if wave > 0.5 else (44, 82, 148)
        if 0.50 < wave < 0.53:                       # crest highlights
            base = (92, 140, 205)
        jitter = (_hash01(x, y, seed + 21) - 0.5) * 0.10
        return _shade(base, (wave - 0.5) * 0.12 + jitter) + (255,)
    return fn


def cobblestone(seed):
    stones = [
        (0, 0, 5, 4), (6, 0, 4, 5), (11, 1, 4, 4),
        (0, 5, 4, 5), (5, 6, 5, 4), (11, 6, 4, 5),
        (1, 11, 5, 4), (7, 11, 4, 5), (12, 12, 3, 3),
        (12, 0, 3, 0),  # filler edges handled below
    ]
    mortar = (84, 80, 76)

    def fn(x, y):
        for sx, sy, sw, sh in stones:
            if sx <= x < sx + sw and sy <= y < sy + sh:
                wob = _smooth01((x - sx) * 0.7, (y - sy) * 0.7, seed)
                base = (140, 138, 134) if wob > 0.5 else (120, 118, 114)
                # rim shading sells the rounded cobbles.
                rim = min(x - sx, y - sy, sx + sw - 1 - x, sy + sh - 1 - y)
                if rim == 0:
                    base = _shade(base, -0.18)
                return _shade(base, (wob - 0.5) * 0.14) + (255,)
        n = _hash01(x, y, seed + 2)
        return _shade(mortar, (n - 0.5) * 0.2) + (255,)
    return fn


def mossy_cobblestone(seed):
    cobble = cobblestone(seed)

    def fn(x, y):
        moss = _smooth01(x * 0.5, y * 0.5, seed + 31)
        if moss > 0.56:
            return (96, 132, 62, 255)
        return cobble(x, y)
    return fn


def planks(seed):
    def fn(x, y):
        board = y // 4
        seam = y % 4 == 0
        offset = (board * 7) % 16                     # staggered joints
        joint = (x + offset) % 16 == 0
        base = (172, 134, 84)
        if seam or joint:
            base = (118, 88, 52)
        grain = _smooth01(x * 0.2, y * 0.9, seed + board)
        if grain > 0.62:
            base = _shade(base, -0.12)
        return _shade(base, (_hash01(x, y, seed) - 0.5) * 0.08) + (255,)
    return fn


def bricks(seed):
    def fn(x, y):
        row = y // 4
        shift = 4 if row % 2 else 0
        bx, by = (x + shift) % 8, y % 4
        if bx == 0 or by == 0:                        # mortar lines
            n = _hash01(x, y, seed + 2)
            return _shade((150, 143, 133), (n - 0.5) * 0.12) + (255,)
        n = _smooth01(x * 0.5, y * 0.5, seed)
        base = (158, 74, 58) if n > 0.5 else (142, 62, 48)
        return _shade(base, (n - 0.5) * 0.16) + (255,)
    return fn


def glass(seed):
    def fn(x, y):
        border = x in (0, N - 1) or y in (0, N - 1)
        if border:
            corner = (x in (0, N - 1)) and (y in (0, N - 1))
            return (232, 244, 250, 245) if corner else (198, 214, 222, 235)
        # Two diagonal shine streaks, faint pane tint, else clear.
        if (x + y) in (6, 7) or (x + y) in (11, 12):
            return (222, 236, 244, 120)
        if (x + y) in (9, 10) and _hash01(x, y, seed) > 0.5:
            return (228, 240, 248, 90)
        return (210, 228, 238, 38)
    return fn


def leaves(seed):
    def fn(x, y):
        hole = _hash01(x, y, seed + 17)
        if hole > 0.82:                              # cut-out gaps
            return (0, 0, 0, 0)
        n = _smooth01(x * 0.6, y * 0.6, seed) * 0.6 + hole * 0.4
        base = (58, 112, 48) if n > 0.52 else (44, 92, 38)
        if _hash01(x, y, seed + 29) > 0.94:          # sunlit tips
            base = (96, 148, 62)
        return _shade(base, (n - 0.5) * 0.22) + (255,)
    return fn


def ore(seed, spot):
    stone_fn = stone(seed)

    def fn(x, y):
        blob = _smooth01(x * 0.55, y * 0.55, seed + 91)
        if blob > 0.62:
            n = _hash01(x, y, seed + 5)
            return _shade(spot, (n - 0.5) * 0.18) + (255,)
        return stone_fn(x, y)
    return fn


def gravel(seed):
    def fn(x, y):
        wob = _smooth01(x * 0.8, y * 0.8, seed)
        pebble = _hash01(x // 2, y // 2, seed + 13)
        if pebble > 0.6:
            base = (142, 132, 122) if wob > 0.5 else (126, 116, 106)
        else:
            base = (108, 100, 92) if wob > 0.5 else (96, 88, 80)
        return _shade(base, (_hash01(x, y, seed) - 0.5) * 0.14) + (255,)
    return fn


def clay(seed):
    return _speckled((158, 164, 172), seed, spread=0.10)


def snow(seed):
    def fn(x, y):
        n = _hash01(x, y, seed)
        drift = _smooth01(x * 0.4, y * 0.4, seed + 3)
        base = (238, 242, 248) if n > 0.4 else (226, 232, 240)
        if _hash01(x, y, seed + 9) > 0.94:          # ice glints
            base = (246, 250, 253)
        return _shade(base, (n - 0.5) * 0.06 + (drift - 0.5) * 0.05) + (255,)
    return fn


def ice(seed):
    def fn(x, y):
        n = _smooth01(x * 0.6, y * 0.6, seed)
        crack = _smooth01(x * 0.8, y * 0.8, seed + 5)
        base = (172, 205, 232) if n > 0.5 else (156, 192, 222)
        if 0.49 < crack < 0.51:
            base = (205, 228, 245)
        jitter = (_hash01(x, y, seed + 15) - 0.5) * 0.10
        return _shade(base, (n - 0.5) * 0.10 + jitter) + (255,)
    return fn


def sandstone(seed):
    def fn(x, y):
        stratum = y // 4
        tone = {0: (228, 212, 168), 1: (216, 198, 152),
                2: (224, 208, 160), 3: (208, 188, 142)}[stratum]
        if y % 4 == 0:
            tone = _shade(tone, -0.10)
        return _shade(tone, (_hash01(x, y, seed) - 0.5) * 0.08) + (255,)
    return fn


def mud(seed):
    def fn(x, y):
        n = _smooth01(x * 0.5, y * 0.5, seed)
        base = (96, 74, 56) if n > 0.5 else (84, 63, 47)
        if 0.52 < _smooth01(x * 0.9, y * 0.4, seed + 8) < 0.545:  # wet streaks
            base = (70, 52, 38)
        return _shade(base, (n - 0.5) * 0.14) + (255,)
    return fn


def basalt(seed):
    def fn(x, y):
        column = _smooth01(x * 0.7, y * 0.15, seed)
        base = (62, 60, 64) if column > 0.5 else (48, 46, 50)
        if 0.49 < column < 0.51:                    # column joints
            base = (34, 33, 36)
        return _shade(base, (_hash01(x, y, seed) - 0.5) * 0.12) + (255,)
    return fn


def peat(seed):
    def fn(x, y):
        n = _smooth01(x * 0.5, y * 0.5, seed)
        base = (78, 58, 44) if n > 0.5 else (66, 48, 36)
        if _hash01(x, y, seed + 21) > 0.9:          # fibrous flecks
            base = (102, 78, 56)
        return _shade(base, (n - 0.5) * 0.16) + (255,)
    return fn


# tile name -> painter seed constant (stable art per tile)
TILES = {
    "grass_top": (grass_top, 1),
    "grass_side": (grass_side, 2),
    "dirt": (dirt, 3),
    "stone": (stone, 4),
    "log_top": (log_top, 5),
    "log_side": (log_side, 6),
    "sand": (sand, 7),
    "water": (water, 8),
    "cobblestone": (cobblestone, 9),
    "mossy_cobblestone": (mossy_cobblestone, 10),
    "planks": (planks, 11),
    "bricks": (bricks, 12),
    "glass": (glass, 13),
    "leaves": (leaves, 14),
    "coal_ore": (lambda seed: ore(seed, (38, 38, 40)), 15),
    "iron_ore": (lambda seed: ore(seed, (196, 166, 142)), 16),
    "gravel": (gravel, 17),
    "clay": (clay, 18),
    "snow": (snow, 19),
    "ice": (ice, 20),
    "sandstone": (sandstone, 21),
    "mud": (mud, 22),
    "red_sand": (red_sand_fn, 23),
    "basalt": (basalt, 24),
    "peat": (peat, 25),
}


def build_all():
    images = {}
    for name, (painter, seed) in TILES.items():
        images[name] = _tile(painter(seed))
    return images


def main():
    check = "--check" in sys.argv[1:]
    images = build_all()
    os.makedirs(OUT, exist_ok=True)
    stale = []
    for name, img in images.items():
        path = os.path.join(OUT, name + ".png")
        if check:
            from io import BytesIO
            buffer = BytesIO()
            img.save(buffer, format="PNG", optimize=True)
            fresh = buffer.getvalue()
            current = open(path, "rb").read() if os.path.isfile(path) else b""
            if fresh != current:
                stale.append(name)
        else:
            img.save(path, format="PNG", optimize=True)
    if check:
        if stale:
            print("gen_textures --check: STALE - regenerate with "
                  "apps/voxel_game/assets/gen_textures.py: " +
                  ", ".join(stale))
            return 1
        print(f"gen_textures --check: in sync ({len(images)} tiles)")
        return 0
    print(f"gen_textures: wrote {len(images)} tiles to {OUT}")
    for name in TILES:
        print(f"  {name}.png")
    return 0


if __name__ == "__main__":
    sys.exit(main())
