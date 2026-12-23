#!/usr/bin/env python3
"""Generate a crisp multi-size PNG-in-ICO gauge + lightning icon (16, 32, 48)."""

import math
import os
import struct
import zlib


def make_png(size: int) -> bytes:
    """Render an RGBA icon with 4x supersampling using pure stdlib."""
    ss = 4
    w = size * ss
    h = size * ss

    cx = (w - 1) * 0.5
    cy = (h - 1) * 0.5
    r_bg = w * 0.46
    corner = w * 0.22

    # Lightning bolt polygon normalized in [-1, 1]
    bolt = [
        (0.08, -0.58),
        (-0.34, 0.08),
        (-0.02, 0.08),
        (-0.14, 0.58),
        (0.36, -0.10),
        (0.04, -0.10),
    ]

    def point_in_poly(px: float, py: float, poly) -> bool:
        inside = False
        n = len(poly)
        j = n - 1
        for i in range(n):
            xi, yi = poly[i]
            xj, yj = poly[j]
            if ((yi > py) != (yj > py)) and (
                px < (xj - xi) * (py - yi) / (yj - yi + 1e-12) + xi
            ):
                inside = not inside
            j = i
        return inside

    def rounded_rect_sdf(px: float, py: float) -> float:
        qx = abs(px - cx) - (r_bg - corner)
        qy = abs(py - cy) - (r_bg - corner)
        ox = max(qx, 0.0)
        oy = max(qy, 0.0)
        return math.hypot(ox, oy) + min(max(qx, qy), 0.0) - corner

    def sample(px: float, py: float):
        d = rounded_rect_sdf(px, py)
        if d > 0.0:
            return (0, 0, 0, 0)

        nx = (px - cx) / (w * 0.44)
        ny = (py - cy) / (h * 0.44)
        dist = math.hypot(nx, ny)
        angle = math.degrees(math.atan2(ny, nx))  # -180..180

        # Base dark-slate rounded tile gradient
        t = (py / h)
        r = int(15 + 14 * t)
        g = int(23 + 18 * t)
        b = int(42 + 24 * t)

        # Subtle outer rim highlight
        if d > -ss * 1.4:
            r, g, b = 51, 65, 85

        # Gauge arc from 135 deg (bottom-left) clockwise through -90 (top) to 45 deg (bottom-right)
        in_arc_band = 0.68 <= dist <= 0.86
        in_gap = 45.0 < angle < 135.0
        if in_arc_band and not in_gap:
            # Color ramp across gauge: emerald -> amber -> rose
            if angle >= 135.0:
                prog = (angle - 135.0) / 270.0
            else:
                prog = (angle + 225.0) / 270.0
            if prog < 0.48:
                r, g, b = 16, 185, 129  # emerald
            elif prog < 0.78:
                r, g, b = 245, 158, 11  # amber
            else:
                r, g, b = 244, 63, 94   # rose

        # Central lightning bolt
        if point_in_poly(nx, ny, bolt):
            bt = max(0.0, min(1.0, (ny + 0.58) / 1.16))
            r = int(56 + (250 - 56) * (1.0 - bt))
            g = int(189 + (204 - 189) * (1.0 - bt))
            b = int(248 + (21 - 248) * (1.0 - bt))

        return (r, g, b, 255)

    # Downsample 4x4 grid per pixel
    raw_rows = bytearray()
    for y in range(size):
        raw_rows.append(0)  # PNG filter type 0
        for x in range(size):
            sr = sg = sb = sa = 0
            for sy in range(ss):
                for sx in range(ss):
                    cr, cg, cb, ca = sample(x * ss + sx + 0.5, y * ss + sy + 0.5)
                    sr += cr * ca
                    sg += cg * ca
                    sb += cb * ca
                    sa += ca
            denom = ss * ss
            out_a = sa // denom
            if sa > 0:
                out_r = min(255, sr // sa)
                out_g = min(255, sg // sa)
                out_b = min(255, sb // sa)
            else:
                out_r = out_g = out_b = 0
            raw_rows.extend((out_r, out_g, out_b, out_a))

    def chunk(tag: bytes, data: bytes) -> bytes:
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)

    ihdr = struct.pack(">IIBBBBB", size, size, 8, 6, 0, 0, 0)
    idat = zlib.compress(bytes(raw_rows), 9)
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", idat) + chunk(b"IEND", b"")


def write_ico(out_path: str, sizes=(16, 32, 48)):
    images = [(s, make_png(s)) for s in sizes]
    header = struct.pack("<HHH", 0, 1, len(images))
    offset = 6 + 16 * len(images)
    entries = bytearray()
    blobs = bytearray()
    for s, data in images:
        entries.extend(
            struct.pack(
                "<BBBBHHII",
                s if s < 256 else 0,
                s if s < 256 else 0,
                0,
                0,
                1,
                32,
                len(data),
                offset,
            )
        )
        blobs.extend(data)
        offset += len(data)
    os.makedirs(os.path.dirname(out_path), exist_ok=True)
    with open(out_path, "wb") as f:
        f.write(header)
        f.write(entries)
        f.write(blobs)


if __name__ == "__main__":
    script_dir = os.path.dirname(os.path.abspath(__file__))
    target = os.path.join(os.path.dirname(script_dir), "res", "app.ico")
    write_ico(target)
    print(f"Generated {target} ({os.path.getsize(target)} bytes)")
