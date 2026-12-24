# Generates res/app.ico for MEQUAVAMP: fangs on a blood-dark rounded square.
import struct, math, os

OUT = r"C:\Users\shrap\mequavamp\res\app.ico"

def tri_fill(px, S, x0, y0, x1, y1, x2, y2, color):
    # scanline triangle fill (BGRA)
    miny = int(min(y0, y1, y2)); maxy = int(max(y0, y1, y2))
    pts = sorted([(y0, x0), (y1, x1), (y2, x2)])
    def edges(y):
        xs = []
        for i in range(len(pts) - 1):
            ya, xa = pts[i]; yb, xb = pts[i + 1]
            if ya <= y <= yb and yb != ya:
                xs.append(xa + (xb - xa) * (y - ya) / (yb - ya))
        for i in range(len(pts) - 1, -1, -1):
            ya, xa = pts[i]; yb, xb = pts[i - 1]
            if yb <= y <= ya and ya != yb:
                xs.append(xa + (xb - xa) * (y - yb) / (ya - yb))
        return (min(xs), max(xs)) if xs else None
    for y in range(max(0, miny), min(S - 1, maxy) + 1):
        e = edges(y + 0.5)
        if not e:
            continue
        for x in range(max(0, int(e[0])), min(S, int(math.ceil(e[1])))):
            px[y][x] = color

def make(S):
    px = [[(0, 0, 0, 0) for _ in range(S)] for _ in range(S)]
    R = max(2, S // 7)
    # background: vertical gradient dark blood
    top = (7, 4, 14)     # stored BGR for RGB(14,4,7) blood-dark
    bot = (2, 1, 4)      # stored BGR for RGB(4,1,2)
    for y in range(S):
        t = y / max(1, S - 1)
        c = (int(top[0] + (bot[0] - top[0]) * t),
             int(top[1] + (bot[1] - top[1]) * t),
             int(top[2] + (bot[2] - top[2]) * t), 255)
        for x in range(S):
            # rounded corners
            cx = cy = None
            if x < R and y < R: cx, cy = R - 0.5, R - 0.5
            elif x >= S - R and y < R: cx, cy = S - R + 0.5, R - 0.5
            elif x < R and y >= S - R: cx, cy = R - 0.5, S - R + 0.5
            elif x >= S - R and y >= S - R: cx, cy = S - R + 0.5, S - R + 0.5
            if cx is not None:
                if math.hypot(x - cx, y - cy) > R:
                    continue
            px[y][x] = c
    # subtle red glow behind fangs (radial, additive-ish)
    gx, gy = S / 2.0, S * 0.42
    for y in range(S):
        for x in range(S):
            d = math.hypot(x - gx, (y - gy) * 1.3)
            g = max(0.0, 1.0 - d / (S * 0.55))
            if g > 0:
                b, gr, r, a = px[y][x]
                px[y][x] = (b, min(255, gr + int(3 * g)),
                            min(255, r + int(34 * g)), a)
    # gum bar
    gy0 = int(S * 0.16); gy1 = int(S * 0.30)
    for y in range(gy0, gy1):
        for x in range(int(S * 0.14), int(S * 0.86)):
            if 0 <= x < S and px[y][x][3]:
                edge = (y == gy0 or y == gy1 - 1)
                px[y][x] = (10, 6, 120 if not edge else 70, 255)  # BGR dark red / darker edge
    # fangs (white, slight taper)
    fang = (235, 230, 240, 255)
    shade = (190, 185, 195, 255)
    w = S * 0.16
    for i, (fx, tipx) in enumerate(((S * 0.30, S * 0.375), (S * 0.54, S * 0.625))):
        bx0, bx1 = fx, fx + w
        tipy = S * (0.78 if i == 0 else 0.72)
        tri_fill(px, S, bx0, gy1 - 1, bx1, gy1 - 1, tipx, tipy, fang)
        # shading stripe on right side of each fang
        tri_fill(px, S, bx1 - w * 0.35, gy1 - 1, bx1, gy1 - 1, tipx, tipy, shade)
    return px

def bmp_bytes(S, px):
    xor = bytearray()
    for y in range(S - 1, -1, -1):  # bottom-up
        for x in range(S):
            b, g, r, a = px[y][x]
            xor += bytes((b, g, r, a))
    # AND mask: 1 = transparent, rows padded to 4 bytes
    andmask = bytearray()
    rowbytes = ((S + 31) // 32) * 4
    for y in range(S - 1, -1, -1):
        row = bytearray(rowbytes)
        for x in range(S):
            if px[y][x][3] == 0:
                row[x // 8] |= (0x80 >> (x % 8))
        andmask += row
    hdr = struct.pack('<IiiHHIIiiII', 40, S, S * 2, 1, 32, 0, len(xor) + len(andmask), 0, 0, 0, 0)
    return hdr + bytes(xor) + bytes(andmask)

def main():
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    sizes = (16, 24, 32, 48, 64)
    blobs = []
    for S in sizes:
        blobs.append((S, bmp_bytes(S, make(S))))
    out = struct.pack('<HHH', 0, 1, len(blobs))
    offset = 6 + 16 * len(blobs)
    for S, blob in blobs:
        w = S if S < 256 else 0
        out += struct.pack('<BBBBHHII', w, w, 0, 0, 1, 32, len(blob), offset)
        offset += len(blob)
    for S, blob in blobs:
        out += blob
    with open(OUT, 'wb') as f:
        f.write(out)
    print("wrote", OUT, len(out), "bytes")

if __name__ == "__main__":
    main()
