# Colores de la captura de canvas.pz.
import struct, sys, zlib
data = open(sys.argv[1], "rb").read()
at, idat = 8, b""
while at < len(data):
    size, kind = struct.unpack(">I4s", data[at:at + 8])
    body = data[at + 8:at + 8 + size]
    if kind == b"IHDR": width, height, depth, color = struct.unpack(">IIBB", body[:10])
    if kind == b"IDAT": idat += body
    at += size + 12
bpp = {2: 3, 6: 4}[color]
raw, rows, before = zlib.decompress(idat), [], bytes(width * bpp)
for y in range(height):
    start = y * (width * bpp + 1)
    mode, line = raw[start], bytearray(raw[start + 1:start + 1 + width * bpp])
    for i in range(len(line)):
        a = line[i - bpp] if i >= bpp else 0
        b, c = before[i], before[i - bpp] if i >= bpp else 0
        p = a + b - c
        paeth = min((abs(p - a), 0, a), (abs(p - b), 1, b), (abs(p - c), 2, c))[2]
        line[i] = (line[i] + [0, a, b, (a + b) // 2, paeth][mode]) & 255
    rows.append(line)
    before = line
scale = width / 200
bad = 0
for name, x, y, want in [
    ("line", 20, 30, (255, 0, 0)), ("crossing", 50, 30, (255, 0, 0)), ("the other line", 50, 52, (255, 0, 0)), ("next to it", 20, 40, (32, 32, 32)),
    ("point over a line", 130, 30, (255, 255, 0)), ("another color", 150, 30, (0, 0, 255)), ("line of no length", 150, 90, (32, 32, 32)),
    ("cut by the sides", 1, 80, (0, 255, 0)), ("cut by the sides", 198, 80, (0, 255, 0)),
]:
    i = int(x * scale) * bpp
    got = tuple(rows[int(y * scale)][i:i + 3])
    if any(abs(g - w) > 2 for g, w in zip(got, want)):
        print("BAD %s: %s, not %s" % (name, got, want)); bad = 1
if not bad: print("canvas ok")
sys.exit(bad)
