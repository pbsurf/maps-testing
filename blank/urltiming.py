#!/usr/bin/env python3
"""Per-request timing summary from replay run dirs (urltiming.txt + results.txt).
usage: urltiming.py [--host substr] <run dir> ..."""
import sys, os, statistics

args = sys.argv[1:]
host = None
if args and args[0] == "--host":
    host = args[1]; args = args[2:]

def pct(v, p):
    if not v: return float("nan")
    v = sorted(v); return v[min(len(v) - 1, int(p/100*len(v)))]

def fmt(v):
    return "n %3d p50 %6.0f p90 %6.0f max %6.0f" % (len(v), pct(v, 50), pct(v, 90), max(v) if v else float("nan"))

for d in args:
    rows = []
    with open(os.path.join(d, "urltiming.txt")) as f:
        hdr = f.readline().split()
        for line in f:
            p = line.split()
            if len(p) != len(hdr): continue
            r = dict(zip(hdr, p))
            for k in hdr[:14]: r[k] = float(r[k])
            if host and host not in r["url"]: continue
            if r["prio"] > 1e18: continue  # non-tile requests
            rows.append(r)
    # last pause (after last gesture) of each segment, absolute epoch
    lastmarks = []
    with open(os.path.join(d, "results.txt")) as f:
        txt = f.read().split("## ")[1:]
    for seg in txt:
        st = None; lp = None
        for line in seg.splitlines():
            p = line.split()
            if p[:1] == ["elapsed"]: st = float(p[p.index("start_epoch") + 1])
            if p[:1] == ["pause"] and p[2] == "at": lp = (float(p[3]), float(p[5]))
        if st and lp: lastmarks.append((st + lp[0], st + lp[0] + lp[1]))

    print("== %s  (%d tile requests)" % (os.path.basename(d.rstrip("/")), len(rows)))
    outc = {}
    for r in rows:
        o = outc.setdefault(r["outcome"], [0, 0]); o[0] += 1; o[1] += r["bytes"]
    print("  outcomes: " + ", ".join("%s %d (%.1f MB)" % (k, v[0], v[1]/1e6) for k, v in sorted(outc.items())))
    # aggregate download rate: bytes spread uniformly over each transfer (first byte to end), 100 ms bins
    bins = {}
    for r in rows:
        if r["outcome"] not in ("ok", "detached_ok"): continue
        te = r["t_end"]; t0 = te - max((r["total_ms"] - r["ttfb_ms"])/1000, 0.001)
        for k in range(int(t0*10), int(te*10) + 1):
            lo, hi = max(t0, k/10), min(te, (k + 1)/10)
            if hi > lo: bins[k] = bins.get(k, 0) + r["bytes"]*(hi - lo)/(te - t0)
    busy = sorted(8*v*10/1e6 for v in bins.values() if 8*v*10/1e6 > 1)
    if busy:
        print("  aggregate Mbit/s (busy 100 ms bins): p50 %.0f p90 %.0f max %.0f" % (pct(busy, 50), pct(busy, 90),
              busy[-1]))
    sent = [r for r in rows if r["t_start"] > 0]
    newc = [r for r in sent if r["new_conn"] > 0]
    print("  new connections %d of %d sent; connect ms %s; tls ms %s" % (len(newc), len(sent),
          fmt([r["conn_ms"] for r in newc]), fmt([r["tls_ms"] for r in newc if r["tls_ms"] > 0])))
    for label, sel in [("ok", lambda r: r["outcome"] == "ok"), ("detached_ok", lambda r: r["outcome"] == "detached_ok")]:
        rs = [r for r in rows if sel(r)]
        if not rs: continue
        q = [1000*(r["t_start"] - r["t_add"]) for r in rs]
        reuse = [r for r in rs if r["new_conn"] == 0]
        ttfb = [r["ttfb_ms"] for r in reuse]
        xfer = [r["total_ms"] - r["ttfb_ms"] for r in rs]
        rate = [8*r["bytes"]/(r["total_ms"] - r["ttfb_ms"])/1000 for r in rs if r["total_ms"] - r["ttfb_ms"] > 5]
        size = [r["bytes"]/1000 for r in rs]
        print("  %-11s queue ms %s" % (label, fmt(q)))
        print("  %-11s ttfb ms (reused conn) %s" % ("", fmt(ttfb)))
        print("  %-11s transfer ms %s; KB %s; Mbit/s per request p50 %.1f" % ("", fmt(xfer), fmt(size),
              pct(rate, 50) if rate else float("nan")))
    # final pause: needed tiles finishing after last gesture, and concurrent detached transfers
    for (t0, t1) in lastmarks:
        fin = [r for r in rows if r["outcome"] == "ok" and r["t_end"] > t0 and r["t_end"] <= t1]
        det = [r for r in rows if r["outcome"] == "detached_ok" and r["t_end"] > t0]
        detbytes = sum(r["bytes"] for r in det)
        if fin:
            last = max(r["t_end"] for r in fin) - t0
            print("  final pause: %d needed tiles done after last gesture, last at +%.2f s; queue ms %s; ttfb ms %s;"
                  " transfer ms %s; detached still running at gesture end %d (%.1f MB)" % (len(fin), last,
                  fmt([1000*(r["t_start"] - r["t_add"]) for r in fin]), fmt([r["ttfb_ms"] for r in fin]),
                  fmt([r["total_ms"] - r["ttfb_ms"] for r in fin]), len(det), detbytes/1e6))
