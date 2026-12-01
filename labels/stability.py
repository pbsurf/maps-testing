#!/usr/bin/env python3
"""Label temporal stability: drive the app through zoom/pan sequences, dump labels at every step (`labels`
automation command), score shown/hidden flips and position jumps (see README.md). Run from the styluslabs/maps
root.

  stability.py run SEQS --out DIR [EXE [EXE2]] [--base] [--repeat N] [--frames K]
                          run each executable (in parallel) N times, score, compare
  stability.py score DIR [DIR2]   rescore saved dumps (DIR: one run, e.g. OUT/a/r0, or OUT/a for all repeats)

SEQS: app automation commands (e.g. `scene ...`), one per line, plus
  zoom NAME LNG LAT Z0 Z1 STEP [ROTATION TILT]          zoom from Z0 to Z1 (either direction) in STEP increments
  pan NAME LNG0 LAT0 LNG1 LAT1 ZOOM STEPS [ROTATION TILT] pan in STEPS steps
  drag NAME LNG LAT ZOOM ROTATION TILT X0,Y0 X1,Y1 SECS  real drag gesture (window px), labels every frame
Lines starting w/ # are comments.
"""

import argparse
import glob
import json
import math
import os
import statistics
import sys
import threading
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "shots"))
import shots  # noqa: E402  (App: ascend under Xvfb w/ --automation)

DEFAULT_EXE = shots.DEFAULT_EXE
NODRAW_SRC = os.path.join(os.path.dirname(os.path.abspath(__file__)), "nodraw.c")
NODRAW_SO = os.path.join("build", "nodraw.so")


def nodraw_shim():
    """build (if needed) and return path of the LD_PRELOAD shim that makes GL draw calls no-ops"""
    if not os.path.exists(NODRAW_SO) or os.path.getmtime(NODRAW_SO) < os.path.getmtime(NODRAW_SRC):
        os.makedirs(os.path.dirname(NODRAW_SO), exist_ok=True)
        if os.system(f"gcc -O2 -shared -fPIC -o {NODRAW_SO} {NODRAW_SRC}") != 0:
            die("building nodraw.so failed")
    return os.path.abspath(NODRAW_SO)


def die(msg):
    sys.exit("stability.py: " + msg)


log = shots.log


## sequences

def parse_seqs(path):
    """list of (command, None) or (None, (name, [view args per step]))"""
    items = []
    with open(path) as f:
        for lineno, line in enumerate(f, 1):
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            w = line.split()
            try:
                if w[0] == "zoom":
                    if len(w) not in (7, 9):
                        raise ValueError
                    name, lng, lat, z0, z1, step = w[1], w[2], w[3], float(w[4]), float(w[5]), abs(float(w[6]))
                    rt = w[7:9] or ["0", "0"]
                    n = int(round(abs(z1 - z0)/step))
                    sgn = 1 if z1 >= z0 else -1
                    views = [f"{lng} {lat} {z0 + sgn*ii*step:.4f} {rt[0]} {rt[1]}" for ii in range(n + 1)]
                    items.append((None, (name, views)))
                elif w[0] == "pan":
                    if len(w) not in (8, 10):
                        raise ValueError
                    name = w[1]
                    lng0, lat0, lng1, lat1, zoom = map(float, w[2:7])
                    n = int(w[7])
                    rt = w[8:10] or ["0", "0"]
                    views = [f"{lng0 + (lng1 - lng0)*ii/n:.7f} {lat0 + (lat1 - lat0)*ii/n:.7f} {zoom} {rt[0]} {rt[1]}"
                             for ii in range(n + 1)]
                    items.append((None, (name, views)))
                elif w[0] == "drag":
                    if len(w) != 10:
                        raise ValueError
                    name = w[1]
                    view = " ".join(w[2:7])
                    items.append((None, (name, {"view": view, "from": w[7], "to": w[8], "secs": float(w[9])})))
                else:
                    items.append((line, None))
            except ValueError:
                die(f"{path}:{lineno}: bad sequence: {line}")
    return items


def capture(exe, items, outdir, test_dir, args, errors):
    """run sequences w/ one app instance, dumps to outdir/NAME/NNN.json"""
    os.makedirs(outdir, exist_ok=True)
    logpath = os.path.join(outdir, "app.log")
    # no drawing (GL draw calls are no-ops) unless --draw or 3D terrain (labels use the terrain depth pass)
    preload = None if (args.draw or args.terrain3d) else nodraw_shim()
    app = shots.App(exe, test_dir, args.size, args.terrain3d, logpath, args.display, args.window, preload)
    try:
        for cmd, seq in items:
            if cmd:
                status, out = app.send(cmd)
                if status != "ok":
                    errors.append(f"{exe}: {cmd}: {status} {out}")
                continue
            name, views = seq
            seqdir = os.path.join(outdir, name)
            os.makedirs(seqdir, exist_ok=True)
            t0 = time.time()
            if isinstance(views, dict):  # drag gesture, labels dumped every frame
                g = views
                app.send("view " + g["view"])
                app.send(f"wait complete {args.timeout}", timeout=args.timeout + 30)
                app.send("labels record " + os.path.abspath(seqdir))
                status, out = app.send(f"drag {g['from']} {g['to']} {g['secs']}", timeout=g["secs"] + 30)
                if status != "ok":
                    errors.append(f"{exe}: {name}: drag: {status} {out}")
                app.send(f"wait complete {args.timeout}", timeout=args.timeout + 30)  # fling, fades
                status, out = app.send("labels record stop")
                log(f"{seqdir}: drag, {out}, {time.time() - t0:.1f} s")
                continue
            for ii, view in enumerate(views):
                app.send("view " + view)
                # first step always settled, so all sequences start from the same state
                if args.frames and ii > 0:
                    status, out = app.send(f"wait frames {args.frames}")
                else:
                    status, out = app.send(f"wait complete {args.timeout}", timeout=args.timeout + 30)
                if status != "ok":
                    errors.append(f"{exe}: {name} step {ii}: wait: {status}\n{out}")
                status, out = app.send("labels " + os.path.abspath(os.path.join(seqdir, f"{ii:03d}.json")))
                if status != "ok":
                    errors.append(f"{exe}: {name} step {ii}: labels: {status}")
            log(f"{seqdir}: {len(views)} steps, {time.time() - t0:.1f} s")
    finally:
        app.close()


## scoring

SHOWN_STATES = ("visible", "fading_in")


def is_shown(l):
    return l["state"] in SHOWN_STATES and not l["occluded"]


def solve(A, b):
    """Gaussian elimination w/ partial pivoting; None if singular"""
    n = len(b)
    M = [row[:] + [b[ii]] for ii, row in enumerate(A)]
    for c in range(n):
        p = max(range(c, n), key=lambda r: abs(M[r][c]))
        if abs(M[p][c]) < 1e-12:
            return None
        M[c], M[p] = M[p], M[c]
        for r in range(c + 1, n):
            f = M[r][c]/M[c][c]
            for k in range(c, n + 1):
                M[r][k] -= f*M[c][k]
    x = [0.0]*n
    for r in range(n - 1, -1, -1):
        x[r] = (M[r][n] - sum(M[r][k]*x[k] for k in range(r + 1, n)))/M[r][r]
    return x


class Projection:
    """world (projected meters) -> screen homography fitted to the tile labels of one dump (exact for a flat
    ground plane; approximate w/ 3D terrain)"""

    def __init__(self, labels):
        pts = [(l["mx"], l["my"], l["x"], l["y"]) for l in labels if "mx" in l and not l["proxy"]]
        self.ok = False
        for _ in range(2):  # fit, drop outliers (e.g. labels w/ elevation), refit
            if len(pts) < 8:
                return
            self._fit(pts)
            if not self.ok:
                return
            good = [p for p in pts if math.dist(self(p[0], p[1]), p[2:]) < 3]
            if len(good) == len(pts):
                break
            pts = good

    def _fit(self, pts):
        mx = statistics.fmean(p[0] for p in pts)
        my = statistics.fmean(p[1] for p in pts)
        s = max(statistics.fmean(abs(p[0] - mx) + abs(p[1] - my) for p in pts), 1e-6)
        self.m = (mx, my, s)
        A = [[0.0]*8 for _ in range(8)]
        b = [0.0]*8
        for X, Y, x, y in pts:
            X, Y = (X - mx)/s, (Y - my)/s
            for row, rhs in (([X, Y, 1, 0, 0, 0, -x*X, -x*Y], x), ([0, 0, 0, X, Y, 1, -y*X, -y*Y], y)):
                for ii in range(8):
                    b[ii] += row[ii]*rhs
                    for jj in range(8):
                        A[ii][jj] += row[ii]*row[jj]
        h = solve(A, b)
        self.ok = h is not None
        self.h = h

    def __call__(self, X, Y):
        mx, my, s = self.m
        X, Y = (X - mx)/s, (Y - my)/s
        h = self.h
        d = h[6]*X + h[7]*Y + 1
        return ((h[0]*X + h[1]*Y + h[2])/d, (h[3]*X + h[4]*Y + h[5])/d)


def load_seq(seqdir):
    steps = []
    for path in sorted(glob.glob(os.path.join(seqdir, "[0-9][0-9][0-9].json"))):
        with open(path) as f:
            d = json.load(f)
        d["proj"] = Projection(d["labels"])
        # identity: text + style; icons (sprite name as text) also get the text of their attached label
        child_text = {l["parent"]: l["text"] for l in d["labels"] if l.get("parent", -1) >= 0}
        for l in d["labels"]:
            ct = child_text.get(l.get("id", -1))
            l["key"] = (l["text"] + (" | " + ct if ct else ""), l["style"])
        d["shown"] = [l for l in d["labels"] if is_shown(l) and "mx" in l]
        d["by_key"] = {}
        for l in d["shown"]:
            d["by_key"].setdefault(l["key"], []).append(l)
        steps.append(d)
    return steps


def quads(l):
    return [list(zip(q[0::2], q[1::2])) for q in l["obbs"]]


def quads_intersect(a, b):
    """separating axis test for two convex quads (lists of 4 points), w/ 0.5 px tolerance"""
    for poly in (a, b):
        for ii in range(4):
            (x0, y0), (x1, y1) = poly[ii], poly[(ii + 1) % 4]
            nx, ny = y0 - y1, x1 - x0
            n = math.hypot(nx, ny) or 1
            pa = [(px*nx + py*ny)/n for px, py in a]
            pb = [(px*nx + py*ny)/n for px, py in b]
            if max(pa) <= min(pb) + 0.5 or max(pb) <= min(pa) + 0.5:
                return False
    return True


def count_overlaps(d):
    """shown labels on screen overlapping another shown label (not their parent/child)"""
    shown = [l for l in d["labels"] if is_shown(l) and on_screen((l["x"], l["y"]), d["camera"]) and l["obbs"]]
    for l in shown:
        qs = quads(l)
        l["_q"] = qs
        xs = [p[0] for q in qs for p in q]
        ys = [p[1] for q in qs for p in q]
        l["_bb"] = (min(xs), min(ys), max(xs), max(ys))
    n = 0
    for ii, l in enumerate(shown):
        for o in shown:
            if o is l or o.get("id") == l.get("parent") or l.get("id") == o.get("parent"):
                continue
            a, b = l["_bb"], o["_bb"]
            if a[0] >= b[2] or b[0] >= a[2] or a[1] >= b[3] or b[1] >= a[3]:
                continue
            if any(quads_intersect(qa, qb) for qa in l["_q"] for qb in o["_q"]):
                n += 1
                break
    return n


def on_screen(pt, cam):
    return 0 <= pt[0] < cam["width"] and 0 <= pt[1] < cam["height"]


def match(l, d):
    """nearest shown label w/ same key in dump d within radius (screen px, label's world position projected
    w/ d's projection); returns (label, distance) or None"""
    p = d["proj"](l["mx"], l["my"])
    best = None
    for o in d["by_key"].get(l["key"], []):
        dd = math.dist(p, (o["x"], o["y"]))
        if best is None or dd < best[1]:
            best = (o, dd)
    return best if best and best[1] <= max(l["w"], 32) else None


BLINK_STEPS = 3

# causes of unexpected vanishes (see vanish_cause()); only new_higher is "justified"
CAUSES = ["new_higher", "freed_higher", "new_same", "new_lower", "old", "hidden", "gone"]


def in_dump(o, d):
    """o (from another dump) has a counterpart in d, shown or not (e.g. occluded)"""
    if "mx" not in o:
        return False
    p = d["proj"](o["mx"], o["my"])
    return any(l["key"] == o["key"] and "mx" in l and math.dist(p, (l["x"], l["y"])) <= max(o["w"], 32)
               for l in d["labels"])


def translated_quads(l, pos):
    dx, dy = pos[0] - l["x"], pos[1] - l["y"]
    return [[(x + dx, y + dy) for x, y in q] for q in quads(l)]


def vanish_cause(l, d0, d1):
    """why shown label l (dump d0) isn't shown in d1: overlapped in d1 by a shown label that wasn't shown in d0
    (new_higher/new_same/new_lower: its int priority vs l's; freed_higher: higher priority but already in d0,
    hidden, e.g. by a label that vanished), only by labels already shown in d0 (old), or by no
    shown label: still in d1 but hidden (hidden: repeat distance, parent, depth/screen) or not in d1 at all (gone:
    killed by the tile's LabelCollider, or tile replaced)"""
    p = d1["proj"](l["mx"], l["my"])
    twin = None  # l's counterpart in d1 (not shown)
    for o in d1["labels"]:
        if o["key"] == l["key"] and "mx" in o and math.dist(p, (o["x"], o["y"])) <= max(l["w"], 32):
            if twin is None or math.dist(p, (o["x"], o["y"])) < math.dist(p, (twin["x"], twin["y"])):
                twin = o
    lq = quads(twin) if twin and twin["obbs"] else translated_quads(l, p)
    if twin:  # icon and its text are shown or hidden together: include the other's box
        lq += [q for o in d1["labels"] if (o.get("id") == twin.get("parent") or o.get("parent") == twin.get("id"))
               and o is not twin for q in quads(o)]
    if not lq:
        return "hidden" if twin else "gone"
    xs = [pt[0] for q in lq for pt in q]
    ys = [pt[1] for q in lq for pt in q]
    bb = (min(xs), min(ys), max(xs), max(ys))
    related = {twin.get("id"), twin.get("parent")} if twin else set()
    over = []
    for o in d1["labels"]:
        if not is_shown(o) or not o["obbs"] or o is twin or o.get("id") in related or o.get("parent") in related - {-1}:
            continue
        oq = quads(o)
        oxs = [pt[0] for q in oq for pt in q]
        oys = [pt[1] for q in oq for pt in q]
        if bb[0] >= max(oxs) or min(oxs) >= bb[2] or bb[1] >= max(oys) or min(oys) >= bb[3]:
            continue
        if any(quads_intersect(qa, qb) for qa in lq for qb in oq):
            over.append(o)
    if not over:
        return "hidden" if twin else "gone"
    new = [o for o in over if "mx" not in o or not match(o, d0)]
    if not new:
        return "old"
    pr = min(int(o["prio"]) for o in new)
    if pr < int(l["prio"]):
        hi = [o for o in new if int(o["prio"]) < int(l["prio"])]
        return "freed_higher" if all(in_dump(o, d0) for o in hi) else "new_higher"
    return "new_same" if pr == int(l["prio"]) else "new_lower"


def score_seq(steps, worst=None):
    """stability metrics for consecutive dumps of one sequence (only labels on screen in both dumps count):
      shown: mean shown labels on screen per step
      overlap: mean shown labels per step overlapping another shown label (OBBs; parent/child pairs excluded)
      vanish: label shown at t, not at t+1 (no shown label w/ same key within match radius)
      appear: the reverse
      unexpected: vanish while zooming in or panning, appear while zooming out or panning (zooming in should
        only add labels, zooming out only remove them)
      blink: vanish at t, back (same key and place) within BLINK_STEPS steps
      jump: matched label at t+1 has a different world position (> 2 px apart, e.g. other candidate of a line)
      key_vanish: text shown at t, none of its labels shown at t+1 (other labels w/ the text not on screen)
      unjust: unexpected vanish not caused by a newly shown, higher priority label overlapping it, i.e. all
        changes that a stable placement could avoid, not just blinks; v_<cause>: unexpected vanishes by cause
        (vanish_cause())
    counts are totals over the sequence; *_rate: per 100 shown labels per step
    """
    m = dict(steps=len(steps), shown=0.0, overlap=0.0, vanish=0, appear=0, unexpected=0, blink=0, jump=0, key_vanish=0,
             unjust=0, **{"v_" + c: 0 for c in CAUSES})
    if not steps:
        return m
    for d in steps:
        m["shown"] += sum(1 for l in d["labels"] if is_shown(l) and on_screen((l["x"], l["y"]), d["camera"]))
    m["shown"] /= len(steps)
    m["overlap"] = statistics.fmean(count_overlaps(d) for d in steps)

    def event(what, l):
        if worst is not None:
            k = (what,) + l["key"]
            worst[k] = worst.get(k, 0) + 1

    for t in range(len(steps) - 1):
        d0, d1 = steps[t], steps[t + 1]
        if not (d0["proj"].ok and d1["proj"].ok):
            m["no_projection"] = m.get("no_projection", 0) + 1
            continue
        dz = d1["camera"]["zoom"] - d0["camera"]["zoom"]
        for src, dst, what in ((d0, d1, "vanish"), (d1, d0, "appear")):
            unexpected = (what == "vanish" and dz > -0.01) or (what == "appear" and dz < 0.01)
            keys_lost = set()
            for l in src["shown"]:
                if not (on_screen((l["x"], l["y"]), src["camera"])
                        and on_screen(dst["proj"](l["mx"], l["my"]), dst["camera"])):
                    continue
                mt = match(l, dst)
                if mt:
                    o = mt[0]
                    if what == "vanish" and math.dist(dst["proj"](l["mx"], l["my"]), dst["proj"](o["mx"], o["my"])) > 2:
                        m["jump"] += 1
                    continue
                m[what] += 1
                if unexpected:
                    m["unexpected"] += 1
                    event(what, l)
                    if what == "vanish":
                        cause = vanish_cause(l, d0, d1)
                        m["v_" + cause] += 1
                        if cause != "new_higher":
                            m["unjust"] += 1
                if what == "vanish":
                    if any(match(l, steps[tt]) for tt in range(t + 2, min(t + 2 + BLINK_STEPS, len(steps)))):
                        m["blink"] += 1
                        event("blink", l)
                    if not any(on_screen((o["x"], o["y"]), dst["camera"]) for o in dst["by_key"].get(l["key"], [])):
                        keys_lost.add(l["key"])
            if what == "vanish":
                m["key_vanish"] += len(keys_lost)
    trans = max(len(steps) - 1, 1)
    for k in ("vanish", "appear", "unexpected", "blink", "jump", "key_vanish", "unjust"):
        m[k + "_rate"] = 100.0*m[k]/trans/max(m["shown"], 1)
    return m


METRICS = ["shown", "overlap", "vanish", "appear", "unexpected", "blink", "jump", "key_vanish", "unjust",
           "unexpected_rate", "unjust_rate", "blink_rate"] + ["v_" + c for c in CAUSES]


def score_run(rundir, worst=None):
    """{seq name: metrics} for one run folder (one app instance)"""
    res = {}
    for seqdir in sorted(glob.glob(os.path.join(rundir, "*", ""))):
        steps = load_seq(seqdir)
        if steps:
            m = score_seq(steps, worst)
            res[os.path.basename(os.path.normpath(seqdir))] = m
    return res


def runs_in(path):
    """run folders: path itself if it has sequence dumps, else its r* subfolders"""
    if glob.glob(os.path.join(path, "*", "000.json")):
        return [path]
    return sorted(p for p in glob.glob(os.path.join(path, "r*")) if os.path.isdir(p))


def summarize(paths, names=None, nworst=15):
    """report table: per sequence and metric, mean [min-max] over runs for each of paths"""
    per = []  # per path: list of {seq: metrics}
    worsts = []
    for path in paths:
        worst = {}
        per.append([score_run(r, worst) for r in runs_in(path)])
        worsts.append(worst)
    seqs = []
    for runs in per:
        for r in runs:
            seqs += [s for s in r if s not in seqs]
    lines = []
    if not names:  # last path component, w/ its parent for run output folders (OUT/a, OUT/b)
        names = []
        for p in paths:
            parts = os.path.normpath(p).split(os.sep)
            names.append("/".join(parts[-2:]) if parts[-1] in ("a", "b") else parts[-1])
    for ii, (name, runs) in enumerate(zip(names, per)):
        lines.append(f"{name}: {paths[ii]} ({len(runs)} runs)")
    lines.append("unexpected: vanish on zoom in/pan, appear on zoom out/pan; blink: gone and back within "
                 f"{BLINK_STEPS} steps; *_rate: per 100 shown labels per step; values: mean [min-max] over runs")
    hdr = f"{'sequence':24s} {'metric':15s}" + "".join(f" {n:>22s}" for n in names)
    lines.append(hdr)
    for seq in seqs:
        for k in METRICS:
            row = f"{seq:24s} {k:15s}"
            for runs in per:
                vals = [r[seq][k] for r in runs if seq in r]
                if not vals:
                    row += f" {'-':>22s}"
                    continue
                mean = statistics.fmean(vals)
                fmt = ".2f" if k.endswith("rate") else ".1f"
                cell = f"{mean:{fmt}}" + (f" [{min(vals):{fmt}}-{max(vals):{fmt}}]" if len(vals) > 1 else "")
                row += f" {cell:>22s}"
            lines.append(row)
    for name, worst in zip(names, worsts):
        if worst and nworst:
            top = sorted(worst.items(), key=lambda kv: -kv[1])[:nworst]
            lines.append(f"\n{name}: most unexpected flips and blinks (all runs and sequences): count event text (style)")
            lines += [f"  {n:4d} {w[0]:6s} {w[1]!r} ({w[2]})" for w, n in top]
    return "\n".join(lines)


## commands

def cmd_run(args):
    items = parse_seqs(args.seqs)
    names = [s[0] for _, s in items if s]
    if len(set(names)) != len(names):
        die("duplicate sequence names")
    exes = args.exe or [DEFAULT_EXE]
    if args.base:
        exes = [os.path.join(args.base, shots.BASE_BUILDDIR, "ascend")] + exes
    if len(exes) > 2:
        die("at most two executables")
    for exe in exes:
        if not os.path.exists(exe):
            die(f"{exe} not found")
    labels = ["a", "b"][:len(exes)]
    for label, exe in zip(labels, exes):
        log(f"{label}: {exe} ({time.ctime(os.path.getmtime(exe))})")
    errors = []
    threads = []
    for label, exe in zip(labels, exes):
        def target(exe=exe, label=label):
            try:
                for rep in range(args.repeat):
                    capture(exe, items, os.path.join(args.out, label, f"r{rep}"),
                            os.path.join(args.test_dir, label), args, errors)
            except SystemExit as e:  # die() in thread only ends the thread
                errors.append(str(e))
        t = threading.Thread(target=target)
        t.start()
        threads.append(t)
    for t in threads:
        t.join()
    text = summarize([os.path.join(args.out, l) for l in labels], [f"{l}" for l in labels])
    text = "\n".join(f"{l}: {e}" for l, e in zip(labels, exes)) + "\n" + text
    if errors:
        text += "\n\nerrors:\n" + "\n".join(errors)
    with open(os.path.join(args.out, "report.txt"), "w") as f:
        f.write(text + "\n")
    print(text)
    return 1 if errors else 0


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    r = sub.add_parser("run", help="run sequences w/ one or two executables, score")
    r.add_argument("seqs")
    r.add_argument("exe", nargs="*", help=f"executables (default {DEFAULT_EXE})")
    r.add_argument("--out", required=True)
    r.add_argument("--base", nargs="?", const=shots.DEFAULT_WORKTREE,
                   help=f"use executable from `shots.py base` worktree (default {shots.DEFAULT_WORKTREE}) as a")
    r.add_argument("--repeat", type=int, default=1, help="runs per executable (A/A noise)")
    r.add_argument("--frames", type=int, default=0,
                   help="wait K frames per step instead of `wait complete` (tiles still loading, fades running)")
    r.add_argument("--size", default="1600x1000", help="Xvfb screen size; window is half width x 0.9 height")
    r.add_argument("--terrain3d", action="store_true", help="enable 3D terrain (default off; implies --draw)")
    r.add_argument("--draw", action="store_true", help="draw frames (default: GL draw calls are no-ops via "
                   "LD_PRELOAD nodraw.so; label placement doesn't need them)")
    r.add_argument("--display", help="run on this X display (e.g. :0, GPU GL) instead of Xvfb (llvmpipe)")
    r.add_argument("--window", help="window size WxH in px (default half screen width x 0.9 height); w/ --display :0"
                   " (3840x2400, pixel scale 2.03), 1707x1920 gives the same map as Xvfb's default (800x900, 0.95)")
    r.add_argument("--timeout", type=float, default=60, help="secs for wait complete")
    r.add_argument("--test-dir", default="build/shots", help="parent of test folders (a/, b/; tile cache kept)")
    s = sub.add_parser("score", help="score saved dumps")
    s.add_argument("dirs", nargs="+")
    s.add_argument("--worst", type=int, default=15, help="list labels w/ most unexpected flips/blinks")
    args = ap.parse_args()
    if args.cmd == "score":
        print(summarize(args.dirs, nworst=args.worst))
        return 0
    if not os.path.exists("tangram-es") or not os.path.exists("assets"):
        die("run from the styluslabs/maps root")
    return cmd_run(args)


if __name__ == "__main__":
    sys.exit(main())
