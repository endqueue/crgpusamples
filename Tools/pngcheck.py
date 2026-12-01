#!/usr/bin/env python3
"""An independent check of the framework's captures, with Python's zlib.

Run with python3 -I. Reads PNGs with zlib (any deflate, not only stored
blocks), so it doesn't share the framework's or imgcmp's code.

  pngcheck.py selftest PNG          the --capture-selftest pattern, byte for byte
  pngcheck.py write-selftest PNG    that pattern written as a PNG (zlib level 0)
  pngcheck.py write PNG W H R G B   a solid image (level 0)
  pngcheck.py edit IN OUT X Y W H DELTA   a copy with a block's RGB moved by DELTA
  pngcheck.py stats A B THRESHOLD   pixels differing by more than THRESHOLD, and the largest difference
"""
import struct
import sys
import zlib

W, H = 333, 77


def read_png(path):
    data = open(path, "rb").read()
    assert data[:8] == b"\x89PNG\r\n\x1a\n", "no signature"
    pos, idat, width, height = 8, b"", None, None
    while pos < len(data):
        (length,) = struct.unpack(">I", data[pos:pos + 4])
        kind = data[pos + 4:pos + 8]
        body = data[pos + 8:pos + 8 + length]
        (crc,) = struct.unpack(">I", data[pos + 8 + length:pos + 12 + length])
        assert zlib.crc32(kind + body) == crc, "bad CRC in %r" % kind
        if kind == b"IHDR":
            width, height, depth, colour, _, _, interlace = struct.unpack(">IIBBBBB", body)
            assert (depth, colour, interlace) == (8, 6, 0), "not 8-bit RGBA"
        elif kind == b"IDAT":
            idat += body
        pos += 12 + length
    raw = zlib.decompress(idat)
    row = 1 + width * 4
    assert len(raw) == row * height
    pixels = bytearray()
    for y in range(height):
        assert raw[y * row] == 0, "filter other than 0"
        pixels += raw[y * row + 1:(y + 1) * row]
    return width, height, bytes(pixels)


def write_png(path, width, height, pixels):
    raw = b"".join(b"\x00" + pixels[y * width * 4:(y + 1) * width * 4] for y in range(height))

    def chunk(kind, body):
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body))

    ihdr = struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", zlib.compress(raw, 0)) + chunk(b"IEND", b""))


def selftest_pattern():
    out = bytearray()
    for y in range(H):
        for x in range(W):
            if y < 64:
                right, bottom = x >= 166, y >= 32
                rgb = {(False, False): (255, 0, 0), (True, False): (0, 255, 0),
                       (False, True): (0, 0, 255), (True, True): (255, 255, 255)}[(right, bottom)]
            else:
                g = x * 255 // (W - 1)
                rgb = (g, g, g)
            out += bytes(rgb) + b"\xff"
    return bytes(out)


def main(argv):
    if argv[1] == "selftest":
        width, height, pixels = read_png(argv[2])
        if (width, height) != (W, H):
            print("selftest: %dx%d, expected %dx%d" % (width, height, W, H))
            return 1
        expected = selftest_pattern()
        bad = sum(1 for i in range(0, len(expected), 4) if pixels[i:i + 4] != expected[i:i + 4])
        print("selftest: %d of %d pixels differ from the pattern" % (bad, W * H))
        return 1 if bad else 0
    if argv[1] == "write-selftest":
        write_png(argv[2], W, H, selftest_pattern())
        return 0
    if argv[1] == "write":
        width, height = int(argv[3]), int(argv[4])
        write_png(argv[2], width, height, bytes([int(argv[5]), int(argv[6]), int(argv[7]), 255]) * (width * height))
        return 0
    if argv[1] == "edit":
        width, height, pixels = read_png(argv[2])
        x0, y0, bw, bh, delta = (int(v) for v in argv[4:9])
        px = bytearray(pixels)
        for y in range(y0, y0 + bh):
            for x in range(x0, x0 + bw):
                for c in range(3):
                    i = (y * width + x) * 4 + c
                    px[i] = max(0, min(255, px[i] + delta))
        write_png(argv[3], width, height, bytes(px))
        return 0
    if argv[1] == "stats":
        wa, ha, a = read_png(argv[2])
        wb, hb, b = read_png(argv[3])
        if (wa, ha) != (wb, hb):
            print("sizes differ")
            return 1
        threshold = int(argv[4])
        differing, largest = 0, 0
        for p in range(wa * ha):
            d = max(abs(a[p * 4 + c] - b[p * 4 + c]) for c in range(4))
            differing += d > threshold
            largest = max(largest, d)
        print("%d of %d pixels differ by more than %d; largest difference %d" % (differing, wa * ha, threshold, largest))
        return 0
    print(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv))
