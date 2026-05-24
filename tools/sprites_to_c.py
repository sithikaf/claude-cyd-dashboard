"""Convert the mascot sprite sheet into a C header for the ESP32 firmware.

Input:  assets/mascot_sheet.png — 3x3 grid of pixel-art mascots on a cream background.
Output: firmware/esp_pc_stats/mascot_sprites.h — 9 RGB565 sprites + index table.

Usage:
    pip install Pillow
    python tools/sprites_to_c.py
"""

from __future__ import annotations

import os
import sys
from pathlib import Path

try:
    from PIL import Image
except ImportError:
    print("Pillow not installed. Run: pip install Pillow", file=sys.stderr)
    sys.exit(1)


ROOT = Path(__file__).resolve().parent.parent
SHEET = ROOT / "assets" / "mascot_sheet.png"
OUT = ROOT / "firmware" / "esp_pc_stats" / "mascot_sprites.h"

GRID_COLS = 3
GRID_ROWS = 3
SPRITE_SIZE = 48                  # output sprite dimensions (square)
TRANSPARENT_565 = 0xF81F          # bright pink — used as the transparency key
ALPHA_THRESHOLD = 128             # PNG-alpha: pixel below this counts as transparent

# Background color of the sprite sheet. Auto-detected at runtime from the
# image corners, but fall back to this if detection fails.
DEFAULT_BG = (239, 233, 206)
BG_TOLERANCE = 35                 # per-channel ± from sampled BG color


def rgb_to_565(r: int, g: int, b: int) -> int:
    return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)


def detect_bg(img: Image.Image) -> tuple[int, int, int]:
    """Sample the four corners (and midpoints of edges) to detect the sheet bg."""
    rgb = img.convert("RGB")
    w, h = rgb.size
    samples = [
        rgb.getpixel((0, 0)),
        rgb.getpixel((w - 1, 0)),
        rgb.getpixel((0, h - 1)),
        rgb.getpixel((w - 1, h - 1)),
        rgb.getpixel((w // 2, 0)),
        rgb.getpixel((0, h // 2)),
    ]
    r = sum(s[0] for s in samples) // len(samples)
    g = sum(s[1] for s in samples) // len(samples)
    b = sum(s[2] for s in samples) // len(samples)
    return (r, g, b)


def is_bg(px, bg) -> bool:
    """True if the pixel is within BG_TOLERANCE of the detected background."""
    r, g, b = px[0], px[1], px[2]
    return (abs(r - bg[0]) <= BG_TOLERANCE
            and abs(g - bg[1]) <= BG_TOLERANCE
            and abs(b - bg[2]) <= BG_TOLERANCE)


def is_transparent(px, bg, has_alpha: bool) -> bool:
    if has_alpha and len(px) >= 4 and px[3] < ALPHA_THRESHOLD:
        return True
    return is_bg(px, bg)


def crop_to_content(tile: Image.Image, bg, has_alpha: bool) -> Image.Image:
    """Trim the background border from a tile, leaving only the mascot."""
    px = tile.load()
    w, h = tile.size
    minx, miny, maxx, maxy = w, h, 0, 0
    found = False
    for y in range(h):
        for x in range(w):
            if not is_transparent(px[x, y], bg, has_alpha):
                if not found:
                    minx = maxx = x; miny = maxy = y; found = True
                else:
                    if x < minx: minx = x
                    if x > maxx: maxx = x
                    if y < miny: miny = y
                    if y > maxy: maxy = y
    if not found:
        return tile  # empty cell — return as-is
    pad = 2
    minx = max(0, minx - pad); miny = max(0, miny - pad)
    maxx = min(w - 1, maxx + pad); maxy = min(h - 1, maxy + pad)
    # Make the crop square so the resize doesn't squish the sprite.
    cw = maxx - minx + 1
    ch = maxy - miny + 1
    side = max(cw, ch)
    cx = (minx + maxx) // 2
    cy = (miny + maxy) // 2
    half = side // 2 + 1
    minx = max(0, cx - half); maxx = min(w - 1, cx + half)
    miny = max(0, cy - half); maxy = min(h - 1, cy + half)
    return tile.crop((minx, miny, maxx + 1, maxy + 1))


def tile_to_565(tile: Image.Image, bg, has_alpha: bool) -> list[int]:
    """Resize the cropped mascot to SPRITE_SIZE and map to RGB565 + transparency."""
    mode = "RGBA" if has_alpha else "RGB"
    sized = tile.resize((SPRITE_SIZE, SPRITE_SIZE), Image.NEAREST).convert(mode)
    px = sized.load()
    out = []
    for y in range(SPRITE_SIZE):
        for x in range(SPRITE_SIZE):
            v = px[x, y]
            if is_transparent(v, bg, has_alpha):
                out.append(TRANSPARENT_565)
            else:
                out.append(rgb_to_565(v[0], v[1], v[2]))
    return out


def format_array(name: str, data: list[int], cols: int = 16) -> str:
    lines = [f"const uint16_t {name}[{SPRITE_SIZE * SPRITE_SIZE}] PROGMEM = {{"]
    for i in range(0, len(data), cols):
        chunk = ", ".join(f"0x{v:04X}" for v in data[i:i + cols])
        lines.append(f"  {chunk},")
    lines.append("};")
    return "\n".join(lines)


def main() -> int:
    if not SHEET.exists():
        print(f"Sprite sheet not found: {SHEET}", file=sys.stderr)
        print("Save the mascot image to that path and re-run.", file=sys.stderr)
        return 2

    raw = Image.open(SHEET)
    has_alpha = raw.mode in ("RGBA", "LA") or "transparency" in raw.info
    img = raw.convert("RGBA" if has_alpha else "RGB")
    W, H = img.size
    cell_w = W // GRID_COLS
    cell_h = H // GRID_ROWS

    bg = detect_bg(raw if has_alpha else img)
    print(f"Sheet {W}x{H} -> {GRID_COLS}x{GRID_ROWS} cells of {cell_w}x{cell_h}")
    print(f"Mode: {raw.mode}{' (alpha-aware)' if has_alpha else ''}, detected bg ≈ rgb{bg}")

    sprites: list[list[int]] = []
    for row in range(GRID_ROWS):
        for col in range(GRID_COLS):
            box = (col * cell_w, row * cell_h, (col + 1) * cell_w, (row + 1) * cell_h)
            tile = img.crop(box)
            cropped = crop_to_content(tile, bg, has_alpha)
            data = tile_to_565(cropped, bg, has_alpha)
            sprites.append(data)
            print(f"  cell ({row},{col}): cropped to {cropped.size[0]}x{cropped.size[1]} -> {SPRITE_SIZE}x{SPRITE_SIZE}")

    parts = [
        "// Auto-generated by tools/sprites_to_c.py. Do not edit by hand.",
        "#pragma once",
        "#include <pgmspace.h>",
        "",
        f"#define MASCOT_W {SPRITE_SIZE}",
        f"#define MASCOT_H {SPRITE_SIZE}",
        f"#define MASCOT_COUNT {len(sprites)}",
        f"#define MASCOT_TRANSPARENT 0x{TRANSPARENT_565:04X}",
        "",
    ]
    for i, sp in enumerate(sprites):
        parts.append(format_array(f"mascot_{i}", sp))
        parts.append("")

    parts.append(f"const uint16_t* const MASCOTS[MASCOT_COUNT] PROGMEM = {{")
    parts.append("  " + ", ".join(f"mascot_{i}" for i in range(len(sprites))) + ",")
    parts.append("};")
    parts.append("")

    OUT.parent.mkdir(parents=True, exist_ok=True)
    OUT.write_text("\n".join(parts), encoding="ascii")
    print(f"Wrote {OUT} ({OUT.stat().st_size:,} bytes)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
