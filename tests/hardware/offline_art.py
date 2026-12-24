"""Small synthetic PNG fixtures for the offline hardware test. Standard library only."""
import math
import struct
import sys
import zlib
from pathlib import Path


def chunk(tag, data):
    return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data))


def cover(n):
    w, h = [(240, 320), (240, 240), (320, 180), (240, 320)][n % 4]
    sky, light, hills, sea = [
        (0x4C3881, 0xFFA36E, 0x9E436F, 0x272450),
        (0x134575, 0x5DD2D5, 0x397898, 0x113358),
        (0xCC414C, 0xFFBD5B, 0x9C4640, 0x50294D),
        (0x312563, 0xEB7E9A, 0x65549F, 0x282451),
        (0x126575, 0xE7ECA5, 0x61A58D, 0x124252),
    ][n % 5]

    def mix(a, b, t):
        t = min(1, max(t, 0))
        return bytes(round(((a >> i) & 255) * (1 - t) + ((b >> i) & 255) * t) for i in (16, 8, 0))

    sun = w * (0.32 + (n * 7 % 5) * 0.095)
    ridge = [math.sin(x * 0.031 + n) * 0.08 + math.cos(x * 0.063) * 0.03 for x in range(w)]
    pixels = bytearray()
    for y in range(h):
        pixels.append(0)
        v = y / h
        row = mix(sky, light, v * 1.65)
        ocean = mix(hills, sea, (v - 0.66) * 3)
        for x in range(w):
            dx = x - sun
            colour = row
            if dx * dx + (y - h * 0.38) ** 2 < (min(w, h) * 0.20) ** 2:
                colour = b"\xff\xee\xc0"
            if v > 0.52 + ridge[x]:
                colour = mix(hills, light, 0.24)
            if v > 0.62 - ridge[w - x - 1]:
                colour = mix(sea, hills, 0.65)
            if v >= 0.68:
                colour = ocean
                if y % 5 == 0 and abs(dx + 10 * math.sin(y)) < w * (1 - v) * 0.48:
                    colour = mix(light, 0xFFF2C2, 0.45)
            # A dark hull and two sails.
            u = (x - w * 0.51) / h
            if (0.47 < v < 0.737 and 0.006 < u < (v - 0.47) * 0.38) or (
                0.55 < v < 0.737 and 0.005 < -u < (v - 0.55) * 0.63
            ):
                colour = b"\xff\xf5\xe5" if u > 0 else b"\xff\x91\x43"
            if 0.75 < v < 0.79 and abs(u) < 0.14 - (v - 0.75):
                colour = b"\x0f\x21\x3c"
            pixels.extend(colour)
    header = struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(
        b"IDAT", zlib.compress(pixels, 6)
    ) + chunk(b"IEND", b"")


if __name__ == "__main__":
    target = Path(sys.argv[1])
    target.mkdir(parents=True, exist_ok=True)
    for index in range(12):
        (target / f"{index}.png").write_bytes(cover(index))
