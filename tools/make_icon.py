# make_icon.py <out.ico> - draws the project's icon (a globe on a dark tile) and
# writes it as a Windows .ico with 16, 24, 32, 48, 64 and 256 pixel pictures.
# Plain Python, no image library. The drawing is our own.
import math, struct, sys, zlib

def draw(n, ss=4):
    m = n * ss
    px = []
    c = (m - 1) / 2.0
    R = m * 0.36                     # the globe
    rad = m * 0.20                   # corner radius of the tile
    for y in range(m):
        row = []
        for x in range(m):
            # the rounded tile
            dx = max(abs(x - c) - (m / 2.0 - rad), 0.0); dy = max(abs(y - c) - (m / 2.0 - rad), 0.0)
            if dx * dx + dy * dy > rad * rad: row.append((0, 0, 0, 0)); continue
            t = y / float(m)
            col = (int(22 + 14 * t), int(34 + 22 * t), int(58 + 40 * t), 255)
            u = (x - c) / R; v = (y - c) / R; d = u * u + v * v
            if d <= 1.0:
                z = math.sqrt(1.0 - d)
                light = max(0.0, (-0.45 * u - 0.55 * v + 0.70 * z)) * 0.75 + 0.30
                lon = math.atan2(u, z); lat = math.asin(max(-1.0, min(1.0, -v)))
                land = (math.sin(lon * 2.3 + 0.6) * math.cos(lat * 2.9 - 0.4) + 0.35 * math.sin(lon * 5.1 + lat * 3.7)) > 0.28
                base = (86, 150, 78) if land else (44, 104, 176)
                if abs(lat) > 1.18: base = (236, 240, 244)
                col = tuple(min(255, int(b * light)) for b in base) + (255,)
            elif d <= 1.0 + 0.16:
                col = (214, 172, 74, 255)                      # a gold ring
            row.append(col)
        px.append(row)
    out = bytearray()
    for y in range(n):
        out.append(0)
        for x in range(n):
            r = g = b = a = 0
            for j in range(ss):
                for i in range(ss):
                    p = px[y * ss + j][x * ss + i]
                    r += p[0] * p[3]; g += p[1] * p[3]; b += p[2] * p[3]; a += p[3]
            if a: out += bytes((r // a, g // a, b // a, a // (ss * ss)))
            else: out += b'\0\0\0\0'
    return bytes(out)

def png(n):
    def chunk(t, d): return struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d) & 0xffffffff)
    return b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', n, n, 8, 6, 0, 0, 0)) + chunk(b'IDAT', zlib.compress(draw(n), 9)) + chunk(b'IEND', b'')

def bmp(n):
    # the classic form, for the small sizes: old readers do not take PNG there
    raw = draw(n); rows = []; mask = []
    for y in range(n):
        line = raw[y * (n * 4 + 1) + 1:(y + 1) * (n * 4 + 1)]
        rows.append(b''.join(bytes((line[i + 2], line[i + 1], line[i], line[i + 3])) for i in range(0, n * 4, 4)))
        bits = bytearray((n + 31) // 32 * 4)
        for x in range(n):
            if line[x * 4 + 3] < 128: bits[x // 8] |= 0x80 >> (x % 8)
        mask.append(bytes(bits))
    head = struct.pack('<IiiHHIIiiII', 40, n, n * 2, 1, 32, 0, 0, 0, 0, 0, 0)
    return head + b''.join(reversed(rows)) + b''.join(reversed(mask))

sizes = [16, 24, 32, 48, 64, 256]
data = [png(n) if n == 256 else bmp(n) for n in sizes]
off = 6 + 16 * len(sizes); ico = struct.pack('<HHH', 0, 1, len(sizes))
for n, d in zip(sizes, data):
    ico += struct.pack('<BBBBHHII', n % 256, n % 256, 0, 0, 1, 32, len(d), off); off += len(d)
open(sys.argv[1], 'wb').write(ico + b''.join(data))
if len(sys.argv) > 2: open(sys.argv[2], 'wb').write(png(256))
