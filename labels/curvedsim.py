#!/usr/bin/env python3
# Count curved-label candidates produced by addCurvedTextLabels (old vs TANGRAM_NEW_CURVED_LABELS)
#  for line features in one layer of the z14 tiles in an mbtiles file.
import sys, sqlite3, gzip, math

def varint(b, i):
    r = s = 0
    while True:
        c = b[i]; i += 1; r |= (c & 0x7f) << s; s += 7
        if c < 0x80: return r, i

def fields(b):
    i = 0
    while i < len(b):
        k, i = varint(b, i); f, t = k >> 3, k & 7
        if t == 0: v, i = varint(b, i)
        elif t == 2: n, i = varint(b, i); v = b[i:i+n]; i += n
        elif t == 1: v = b[i:i+8]; i += 8
        elif t == 5: v = b[i:i+4]; i += 4
        yield f, v

def packed(b):
    i, out = 0, []
    while i < len(b): v, i = varint(b, i); out.append(v)
    return out

def zz(n): return (n >> 1) ^ -(n & 1)

def decode_lines(geom, extent):
    lines, x, y, i, cur = [], 0, 0, 0, None
    while i < len(geom):
        cmd, cnt = geom[i] & 7, geom[i] >> 3; i += 1
        if cmd == 7: continue
        for _ in range(cnt):
            x += zz(geom[i]); y += zz(geom[i+1]); i += 2
            if cmd == 1: cur = []; lines.append(cur)
            cur.append((x/extent, y/extent))
    return lines

def layer_lines(tile, name):
    for f, v in fields(tile):
        if f != 3: continue
        lf = list(fields(v)); lname = next(bytes(x) for k, x in lf if k == 1).decode()
        if lname != name: continue
        extent = next((x for k, x in lf if k == 5), 4096)
        for k, feat in lf:
            if k != 2: continue
            ff = dict(fields(feat))
            if ff.get(3) == 2: yield from decode_lines(packed(ff[4]), extent)

def norm(v):
    l = math.hypot(*v); return (v[0]/l, v[1]/l)

def curved(line, tileSize, width, new):
    pts = [(line[0][0], line[0][1], 0.0)]; s = 0.0
    for a, b in zip(line, line[1:]):
        d = math.dist(a, b)
        if d > 0: s += d; pts.append((b[0], b[1], s))
    px = 1.0/tileSize; labelLength = width*px; minLength = labelLength*0.6
    sqDirLimit = 1.7**2; sampleWindow = px*50; flipTol = 0.17
    if s < minLength: return []
    n = len(pts)
    seg = lambda k: norm((pts[k+1][0]-pts[k][0], pts[k+1][1]-pts[k][1]))
    ranges = []
    for i in range(n-1):
        if new:
            x, y, _ = pts[i]; tol = 0.0005
            if x < -tol or x > 1+tol or y < -tol or y > 1+tol: continue
        flips = 0; lastAngle = 0; sumAngle = 0; lastBreak = 0
        d1 = seg(i)
        for j in range(i+1, n-1):
            d2 = seg(j); split = False
            if (d1[0]+d2[0])**2 + (d1[1]+d2[1])**2 < sqDirLimit: split = True
            else:
                ang = d1[0]*d2[1] - d1[1]*d2[0]
                if abs(ang) > flipTol:
                    if (lastAngle > 0 and ang < 0) or (lastAngle < 0 and ang > 0): flips += 1
                    lastAngle = ang
                if flips > 2: split = True
                else: sumAngle += abs(ang)
            if not split:
                for k in range(j-1, i-1, -1):
                    dk = seg(k)
                    if (dk[0]+d2[0])**2 + (dk[1]+d2[1])**2 < sqDirLimit: split = True
                    if pts[k][2] < pts[j][2] - sampleWindow: break
            if new:
                length = pts[j][2] - pts[i][2]
                if length > labelLength or (length > minLength and split):
                    period = 30*px; sg = int(pts[i][2]/period)
                    sp = sg+1 if not ranges else int(pts[ranges[-1][0]][2]/period)
                    if sg == sp:
                        if ranges[-1][2] <= sumAngle: break
                        ranges.pop()
                    ranges.append((i, j+1, sumAngle)); break
                elif split: break
                else: d1 = d2
            else:
                if split:
                    if pts[j][2] - pts[i][2] > minLength: ranges.append((i, j+1, sumAngle))
                    lastBreak = j; break
                d1 = d2
        if not new and lastBreak == 0 and s - pts[i][2] > minLength:
            ranges.append((i, n, sumAngle))
    return ranges

def main():
    db, layer = sys.argv[1], sys.argv[2]
    width = float(sys.argv[3]) if len(sys.argv) > 3 else 28
    c = sqlite3.connect(f'file:{db}?mode=ro', uri=True)
    tot = {False: [0, 0], True: [0, 0]}; nlines = npts = 0; worst = []
    for z, x, y, data in c.execute('select zoom_level, tile_column, tile_row, tile_data from tiles where zoom_level=14'):
        tile = gzip.decompress(data) if data[:2] == b'\x1f\x8b' else data
        tl = tp = 0; per = {}
        for line in layer_lines(tile, layer):
            if len(line) <= 2: continue
            nlines += 1; npts += len(line)
            for new in (False, True):
                r = curved(line, 256, width, new)
                tot[new][0] += len(r); tot[new][1] += sum(e-s for s, e, _ in r)
                per[new] = per.get(new, 0) + len(r)
        if per: worst.append((per[False], per[True], f'{z}/{x}/{y}'))
    print(f'{layer}: {nlines} lines (>2 pts), {npts} points; label width {width}px')
    for new in (False, True):
        print(f"  {'new' if new else 'old'}: {tot[new][0]} candidates, {tot[new][1]} points held in candidates")
    for o, nw, t in sorted(worst, reverse=True)[:5]: print(f'  tile {t}: old {o}, new {nw}')

main()
