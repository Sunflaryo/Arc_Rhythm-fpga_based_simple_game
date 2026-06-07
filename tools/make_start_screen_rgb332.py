#!/usr/bin/env python3
"""Generate the VGA start-screen RGB332 ROM image from an opening image."""

from __future__ import annotations

import argparse
from pathlib import Path

WIDTH = 320
HEIGHT = 240


def center_crop_resize(image):
    from PIL import Image

    image = image.convert("RGB")
    src_w, src_h = image.size
    target_ratio = WIDTH / HEIGHT
    src_ratio = src_w / src_h

    if src_ratio > target_ratio:
        crop_w = int(round(src_h * target_ratio))
        left = (src_w - crop_w) // 2
        box = (left, 0, left + crop_w, src_h)
    else:
        crop_h = int(round(src_w / target_ratio))
        top = (src_h - crop_h) // 2
        box = (0, top, src_w, top + crop_h)

    try:
        resample = Image.Resampling.LANCZOS
    except AttributeError:
        resample = Image.LANCZOS
    return image.crop(box).resize((WIDTH, HEIGHT), resample)


def rgb_to_rgb332(r: int, g: int, b: int) -> int:
    return ((r >> 5) << 5) | ((g >> 5) << 2) | (b >> 6)


def main() -> int:
    repo_root = Path(__file__).resolve().parents[2]
    project_root = Path(__file__).resolve().parents[1]
    default_source = repo_root / "arcaea--resourses" / "opening2.jpg"
    default_output = project_root / "ip" / "vga_scene_avl" / "start_screen_rgb332.hex"

    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", type=Path, default=default_source,
                        help="source opening image")
    parser.add_argument("--output", type=Path, default=default_output,
                        help="destination RGB332 hex file")
    args = parser.parse_args()

    from PIL import Image

    image = center_crop_resize(Image.open(args.source))
    pixels = image.tobytes()
    args.output.parent.mkdir(parents=True, exist_ok=True)
    with args.output.open("w", encoding="ascii", newline="\n") as fp:
        for i in range(0, len(pixels), 3):
            fp.write(f"{rgb_to_rgb332(pixels[i], pixels[i + 1], pixels[i + 2]):02X}\n")

    print(f"Wrote {WIDTH * HEIGHT} RGB332 pixels to {args.output}")
    print(f"Source: {args.source}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
