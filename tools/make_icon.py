"""Draws vnhook-launcher's icon (src/launcher/vnhook.ico): a speech bubble with
two lines of text on a blue-violet tile. Pure Python, no image libraries:

    python tools/make_icon.py
"""
import math
import struct
import sys
import zlib
from pathlib import Path

TOP_LEFT = (0x5B, 0x7C, 0xFA)
BOTTOM_RIGHT = (0x9B, 0x5C, 0xF6)


def rounded_rect(x, y, x0, y0, x1, y1, r):
    """Signed distance to a rounded rectangle (negative inside)."""
    cx, cy = (x0 + x1) / 2, (y0 + y1) / 2
    hx, hy = (x1 - x0) / 2 - r, (y1 - y0) / 2 - r
    dx, dy = abs(x - cx) - hx, abs(y - cy) - hy
    outside = math.hypot(max(dx, 0), max(dy, 0))
    return outside + min(max(dx, dy), 0) - r


def triangle(x, y, a, b, c):
    """True inside the triangle abc."""
    def side(p, q):
        return (x - q[0]) * (p[1] - q[1]) - (p[0] - q[0]) * (y - q[1])
    d1, d2, d3 = side(a, b), side(b, c), side(c, a)
    neg = d1 < 0 or d2 < 0 or d3 < 0
    pos = d1 > 0 or d2 > 0 or d3 > 0
    return not (neg and pos)


def shade(x, y):
    """RGBA of the point (x, y) in the unit square, or None if transparent."""
    if rounded_rect(x, y, 0.03, 0.03, 0.97, 0.97, 0.22) > 0:
        return None
    t = (x + y) / 2
    tile = tuple(round(a + (b - a) * t) for a, b in zip(TOP_LEFT, BOTTOM_RIGHT))
    bubble = rounded_rect(x, y, 0.19, 0.22, 0.81, 0.66, 0.13) <= 0 or triangle(
        x, y, (0.30, 0.60), (0.47, 0.60), (0.27, 0.81))
    if not bubble:
        return tile + (255,)
    for (x0, x1, yc) in ((0.31, 0.69, 0.37), (0.31, 0.56, 0.505)):
        if rounded_rect(x, y, x0, yc - 0.034, x1, yc + 0.034, 0.034) <= 0:
            return tile + (255,)
    return (255, 255, 255, 255)


def render(size, ss=4):
    rows = []
    for py in range(size):
        row = bytearray()
        for px in range(size):
            acc = [0, 0, 0, 0]
            for sy in range(ss):
                for sx in range(ss):
                    c = shade((px + (sx + 0.5) / ss) / size, (py + (sy + 0.5) / ss) / size)
                    if c:
                        # Premultiplied, so edges blend without dark fringes.
                        acc[0] += c[0] * c[3]
                        acc[1] += c[1] * c[3]
                        acc[2] += c[2] * c[3]
                        acc[3] += c[3]
            a = acc[3]
            if a == 0:
                row += b"\0\0\0\0"
            else:
                row += bytes((round(acc[0] / a), round(acc[1] / a), round(acc[2] / a), round(a / (ss * ss))))
        rows.append(bytes(row))
    return rows


def png(size, rows):
    raw = b"".join(b"\0" + r for r in rows)

    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data) & 0xFFFFFFFF)

    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", size, size, 8, 6, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


def main():
    sizes = (256, 64, 48, 32, 24, 16)
    images = [png(s, render(s, 3 if s >= 128 else 6)) for s in sizes]
    header = struct.pack("<HHH", 0, 1, len(images))
    offset = 6 + 16 * len(images)
    entries = b""
    for s, data in zip(sizes, images):
        entries += struct.pack("<BBBBHHII", s % 256, s % 256, 0, 0, 1, 32, len(data), offset)
        offset += len(data)
    out = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(__file__).resolve().parent.parent / "src/launcher/vnhook.ico"
    out.write_bytes(header + entries + b"".join(images))
    print(f"wrote {out}")


if __name__ == "__main__":
    main()
