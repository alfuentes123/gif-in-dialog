#!/usr/bin/env python3
"""Pure-Python (stdlib-only) generator for resources/app.ico (16x16 & 32x32 32bpp RGBA)."""

import math
import struct
from pathlib import Path


def make_ico_image_bmp(width: int, height: int, pixels_rgba: list[tuple[int, int, int, int]]) -> bytes:
    """Create a 32bpp BGRA BMP-in-ICO DIB (XOR mask + 1bpp AND mask)."""
    # BITMAPINFOHEADER (40 bytes), height is 2*height for XOR + AND masks in ICO
    bih = struct.pack(
        "<IiiHHIIiiII",
        40,              # biSize
        width,           # biWidth
        height * 2,      # biHeight (XOR + AND)
        1,               # biPlanes
        32,              # biBitCount
        0,               # biCompression = BI_RGB
        width * height * 4,
        0, 0, 0, 0
    )
    xor_bytes = bytearray()
    # Bottom-up rows
    for y in range(height - 1, -1, -1):
        for x in range(width):
            r, g, b, a = pixels_rgba[y * width + x]
            xor_bytes.extend((b, g, r, a))

    # 1bpp AND mask, rows padded to 4-byte boundary
    and_row_bytes = ((width + 31) // 32) * 4
    and_bytes = bytearray(and_row_bytes * height)
    for y in range(height - 1, -1, -1):
        row_offset = (height - 1 - y) * and_row_bytes
        for x in range(width):
            _, _, _, a = pixels_rgba[y * width + x]
            if a == 0:
                and_bytes[row_offset + (x // 8)] |= (1 << (7 - (x % 8)))

    return bih + bytes(xor_bytes) + bytes(and_bytes)


def render_icon_pixels(size: int) -> list[tuple[int, int, int, int]]:
    """Render a crisp dialog bubble + sparkle icon at the requested size."""
    pixels: list[tuple[int, int, int, int]] = []
    for y in range(size):
        for x in range(size):
            nx = (x + 0.5) / size
            ny = (y + 0.5) / size

            # Rounded chat/dialog bubble in center-left
            bx0, bx1 = 0.08, 0.80
            by0, by1 = 0.16, 0.76
            rad = 0.14
            cx = min(max(nx, bx0 + rad), bx1 - rad)
            cy = min(max(ny, by0 + rad), by1 - rad)
            dist_bubble = math.hypot(nx - cx, ny - cy)

            # Bubble tail
            in_tail = (0.20 <= nx <= 0.36) and (0.74 <= ny <= 0.88) and (nx - 0.20 <= 0.88 - ny + 0.04)

            # Star/sparkle in top-right corner
            sx, sy = 0.76, 0.26
            dx = abs(nx - sx)
            dy = abs(ny - sy)
            sparkle_dist = (dx * 0.55 + dy * 0.55) if (dx + dy) > 0 else 0
            in_sparkle = (dx < 0.055 and dy < 0.19) or (dy < 0.055 and dx < 0.19) or (sparkle_dist < 0.10 and dx < 0.11 and dy < 0.11)

            if in_sparkle:
                # Bright golden yellow sparkle with crisp warm border
                core = (dx < 0.03 and dy < 0.12) or (dy < 0.03 and dx < 0.12)
                if core:
                    pixels.append((255, 245, 160, 255))
                else:
                    pixels.append((255, 196, 36, 255))
            elif dist_bubble <= rad or in_tail:
                # Header bar of mini dialog
                if ny < 0.31 and dist_bubble <= rad - 0.02:
                    pixels.append((36, 118, 224, 255))
                elif dist_bubble > rad - 0.045 and not in_tail:
                    pixels.append((28, 86, 175, 255))
                else:
                    # Dialog body with two tiny button pills
                    in_btn_yes = (0.20 <= nx <= 0.44) and (0.53 <= ny <= 0.65)
                    in_btn_no = (0.50 <= nx <= 0.70) and (0.53 <= ny <= 0.65)
                    if in_btn_yes:
                        pixels.append((46, 175, 110, 255))
                    elif in_btn_no:
                        pixels.append((205, 214, 226, 255))
                    else:
                        pixels.append((248, 251, 255, 255))
            else:
                pixels.append((0, 0, 0, 0))
    return pixels


def write_ico(path: Path, sizes: list[int]) -> None:
    images = [make_ico_image_bmp(s, s, render_icon_pixels(s)) for s in sizes]
    count = len(sizes)
    header = struct.pack("<HHH", 0, 1, count)
    offset = 6 + 16 * count
    entries = bytearray()
    for s, img in zip(sizes, images):
        w_byte = 0 if s >= 256 else s
        h_byte = 0 if s >= 256 else s
        entries.extend(struct.pack("<BBBBHHII", w_byte, h_byte, 0, 0, 1, 32, len(img), offset))
        offset += len(img)
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(header + bytes(entries) + b"".join(images))


def main() -> None:
    root = Path(__file__).resolve().parent.parent
    ico_path = root / "resources" / "app.ico"
    write_ico(ico_path, [16, 32])
    print(f"Generated {ico_path} ({ico_path.stat().st_size} bytes)")


if __name__ == "__main__":
    main()
