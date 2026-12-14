"""Renders res/app.ico: a squircle night sky with a black notch at the top edge and a
glass pill at the bottom. Pure Python (zlib + struct), supersampled for clean edges.
Run once after changing the design:  python tools/make_icon.py"""
import math
import os
import struct
import zlib

SIZES = [16, 20, 24, 32, 40, 48, 64, 256]
SS = 4  # supersampling per axis


def sd_round_box(px, py, cx, cy, hw, hh, r):
    qx = abs(px - cx) - hw + r
    qy = abs(py - cy) - hh + r
    ox, oy = max(qx, 0.0), max(qy, 0.0)
    return math.hypot(ox, oy) + min(max(qx, qy), 0.0) - r


def over(dst, src):
    sr, sg, sb, sa = src
    dr, dg, db, da = dst
    a = sa + da * (1 - sa)
    if a <= 0:
        return (0.0, 0.0, 0.0, 0.0)
    return ((sr * sa + dr * da * (1 - sa)) / a, (sg * sa + dg * da * (1 - sa)) / a,
            (sb * sa + db * da * (1 - sa)) / a, a)


def squircle(u, v, cx, cy, h, n=5.0):
    """< 0 inside a superellipse (the Mac's icon shape) of half-size h."""
    x, y = abs(u - cx) / h, abs(v - cy) / h
    return (x ** n + y ** n) ** (1.0 / n) - 1.0


def shade(u, v):
    """Phase 20 icon: a night-sky squircle with a black notch pouring light out of its top
    edge, and a frosted glass pill (the dock / corner bar) at the bottom. Straight alpha."""
    c = (0.0, 0.0, 0.0, 0.0)
    T = 0.05  # top edge of the tile
    if squircle(u, v, 0.5, 0.5, 0.45) > 0:
        return c
    # sky: deep indigo at the top -> violet -> warm magenta glow at the bottom
    t = min(1.0, max(0.0, (v - T) / 0.9))
    top, mid, bot = (0.07, 0.08, 0.22), (0.30, 0.16, 0.55), (0.92, 0.30, 0.48)
    if t < 0.6:
        k = t / 0.6
        col = tuple(top[i] + (mid[i] - top[i]) * k for i in range(3))
    else:
        k = (t - 0.6) / 0.4
        col = tuple(mid[i] + (bot[i] - mid[i]) * k for i in range(3))
    c = over(c, (*col, 1.0))
    # light pouring out of the notch
    d = math.hypot((u - 0.5) / 1.3, v - 0.30)
    c = over(c, (1.0, 0.86, 0.95, max(0.0, 0.34 * (1 - d / 0.34)) ** 1.4))
    # the notch: hangs from the top edge, concave shoulders, round bottom corners
    hw, nb, sr = 0.19, 0.29, 0.045
    inside = sd_round_box(u, v, 0.5, (T - 0.1 + nb) / 2, hw, (nb - T + 0.1) / 2, 0.075) <= 0
    if not inside and v < T + sr and hw <= abs(u - 0.5) <= hw + sr:
        inside = math.hypot(abs(u - 0.5) - (hw + sr), v - (T + sr)) >= sr
    if inside and v >= 0.0:
        c = over(c, (0.0, 0.0, 0.01, 1.0))
        if (u - 0.62) ** 2 + (v - 0.175) ** 2 <= 0.024 ** 2:  # status dot
            c = over(c, (0.20, 0.84, 0.36, 1.0))
    # frosted glass pill with app dots
    if sd_round_box(u, v, 0.5, 0.77, 0.31, 0.085, 0.085) <= 0:
        c = over(c, (1, 1, 1, 0.22))
        if v < 0.77:
            c = over(c, (1, 1, 1, 0.10 * (0.77 - v) / 0.085))
        for i, col in enumerate([(1.0, 0.45, 0.35), (1.0, 0.80, 0.25), (0.35, 0.85, 0.55), (0.40, 0.70, 1.0)]):
            cx = 0.305 + i * 0.13
            if (u - cx) ** 2 + (v - 0.77) ** 2 <= 0.043 ** 2:
                c = over(c, (*col, 1.0))
    # rim light along the top of the tile
    edge = -squircle(u, v, 0.5, 0.5, 0.45)
    if edge < 0.025 and v < 0.5:
        c = over(c, (1, 1, 1, 0.18 * (1 - edge / 0.025) * (1 - v / 0.5)))
    return c


def render(size):
    rows = []
    for y in range(size):
        row = bytearray([0])  # PNG filter type 0
        for x in range(size):
            acc = [0.0, 0.0, 0.0, 0.0]
            for sy in range(SS):
                for sx in range(SS):
                    u = (x + (sx + 0.5) / SS) / size
                    v = (y + (sy + 0.5) / SS) / size
                    r, g, b, a = shade(u, v)
                    acc[0] += r * a
                    acc[1] += g * a
                    acc[2] += b * a
                    acc[3] += a
            n = SS * SS
            a = acc[3] / n
            if a > 0:
                rgb = [min(255, round(acc[i] / acc[3] * 255)) for i in range(3)]
            else:
                rgb = [0, 0, 0]
            row += bytes(rgb + [round(a * 255)])
        rows.append(bytes(row))
    raw = b"".join(rows)

    def chunk(tag, data):
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)

    ihdr = struct.pack(">IIBBBBB", size, size, 8, 6, 0, 0, 0)
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b"")


def main():
    pngs = [render(s) for s in SIZES]
    header = struct.pack("<HHH", 0, 1, len(SIZES))
    offset = 6 + 16 * len(SIZES)
    entries = b""
    for s, png in zip(SIZES, pngs):
        dim = 0 if s >= 256 else s
        entries += struct.pack("<BBBBHHII", dim, dim, 0, 0, 1, 32, len(png), offset)
        offset += len(png)
    out = os.path.join(os.path.dirname(__file__), "..", "res", "app.ico")
    with open(out, "wb") as f:
        f.write(header + entries + b"".join(pngs))
    print("wrote", os.path.normpath(out))


if __name__ == "__main__":
    main()
