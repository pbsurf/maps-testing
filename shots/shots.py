#!/usr/bin/env python3
"""Before/after screenshots of the Ascend app (see README.md). Run from the styluslabs/maps root.

  shots.py run VIEWS --out DIR [EXE [EXE2]]   screenshots of each view w/ EXE (default build/Release/ascend);
                                               w/ EXE2 (or --base), also side-by-side + diff images and a
                                               report of the regions w/ most differing pixels
  shots.py base [--rev REV] [--tangram-rev REV] [--worktree DIR]
                                               build REV (default HEAD) in a git worktree, for --base

VIEWS is a file of app automation commands (see `testing/uidrive.sh <fifo> help`), one per line, plus
  view NAME LNG LAT ZOOM [ROTATION TILT]   set camera, wait for view complete, save NAME.png
Lines starting w/ # are comments. Commands apply to the views after them (e.g. `scene` updates).
"""

import argparse
import os
import resource
import shutil
import subprocess
import sys
import tempfile
import threading
import time

from PIL import Image, ImageChops

DEFAULT_EXE = "build/Release/ascend"
DEFAULT_WORKTREE = "../explore-base"
BASE_BUILDDIR = "build/Release"


def die(msg):
    sys.exit("shots.py: " + msg)


def log(msg):
    print(msg, file=sys.stderr, flush=True)


## app driver

def free_display(start=90):
    """X display number w/o a lock file (xvfb-run -a can race when two runs start together)"""
    with _display_lock:
        n = start
        while os.path.exists(f"/tmp/.X{n}-lock") or n in _displays_used:
            n += 1
        _displays_used.add(n)
        return n


_display_lock = threading.Lock()
_displays_used = set()


class App:
    """ascend running under Xvfb (or on an existing X display) w/ --automation <fifo>, in test mode w/ a test
    folder that keeps only its tile cache between runs"""

    def __init__(self, exe, test_dir, size, terrain3d, logfile, display=None, window=None, draw=False):
        self.exe = exe
        self.tmp = tempfile.mkdtemp(prefix="ascend-shots-")
        self.fifo = os.path.join(self.tmp, "cmd")
        os.mkfifo(self.fifo)
        self.out_path = self.fifo + ".out"
        # keep tile cache only, so every run starts w/ default config and map sources
        os.makedirs(test_dir, exist_ok=True)
        for name in os.listdir(test_dir):
            path = os.path.join(test_dir, name)
            if name == "cache":
                continue
            if os.path.isdir(path) and not os.path.islink(path):
                shutil.rmtree(path)
            else:
                os.unlink(path)
        cmd = [exe, "--automation", self.fifo, "--test-dir", test_dir,
               "--terrain_3d.enabled", "true" if terrain3d else "false"]
        if window:
            w, h = window.split("x")
            cmd += ["--ui.position", f"[0, 0, {int(w)}, {int(h)}]"]
        env = None
        if display:
            # real display (GPU GL; Xvfb uses llvmpipe software GL): window is half screen width x 0.9 height
            env = dict(os.environ, DISPLAY=display)
        else:
            cmd = ["xvfb-run", "-n", str(free_display()), "-s", f"-screen 0 {size}x24"] + cmd
        log("+ " + (f"DISPLAY={display} " if display else "") + " ".join(cmd))
        self.logf = open(logfile, "w")
        # core dumps go to systemd-coredump (`coredumpctl list`); raise the soft limit in case this shell's is 0
        self.proc = subprocess.Popen(cmd, stdin=subprocess.DEVNULL, stdout=self.logf, stderr=subprocess.STDOUT,
                                     preexec_fn=allow_core_dumps, env=env)
        deadline = time.time() + 30
        while not os.path.exists(self.out_path):
            if self.proc.poll() is not None or time.time() > deadline:
                die(f"{exe} did not start automation (see {logfile}); built w/ AUTOMATION=0?")
            time.sleep(0.1)
        self.out = open(self.out_path)
        # w/o drawing, frames still update map and UI (tiles, labels, 3D terrain depth pass), and screenshots get
        #  a drawn frame; much faster under Xvfb (llvmpipe), and doesn't take CPU from tile building
        if not draw:
            status, out = self.send("draw off")
            if status != "ok":
                log(f"{exe}: `draw off` not supported, drawing every frame ({status})")

    def send(self, line, timeout=120):
        """send command, return (status, output)"""
        with open(self.fifo, "w") as f:
            f.write(line + "\n")
        reply = []
        deadline = time.time() + timeout
        buf = ""
        while True:
            chunk = self.out.readline()
            if chunk:
                buf += chunk
                if not chunk.endswith("\n"):
                    continue
                if buf == "\n":
                    break
                reply.append(buf.rstrip("\n"))
                buf = ""
                continue
            if self.proc.poll() is not None:
                die(f"{self.exe} exited while running: {line}{self.crash_info()}")
            if time.time() > deadline:
                die(f"no reply from {self.exe} to: {line}")
            time.sleep(0.02)
        # reply: "> command", status, output lines
        status = reply[1] if len(reply) > 1 else ""
        return status, "\n".join(reply[2:])

    def crash_info(self):
        """if app was killed by a signal (xvfb-run exits w/ 128 + signal): where to find the core dump"""
        code = self.proc.returncode
        if code is None or code <= 128:
            return ""
        exe = os.path.abspath(self.exe)
        return (f"\nCRASHED: signal {code - 128}; core dump: `coredumpctl list {exe}`, backtrace: "
                f"`coredumpctl debug {exe}` (then `thread apply all bt`)")

    def close(self):
        if self.proc.poll() is None:
            try:
                self.send("quit", timeout=10)
                self.proc.wait(timeout=20)
            except (SystemExit, subprocess.TimeoutExpired):
                self.proc.kill()
                self.proc.wait()
        self.logf.close()
        shutil.rmtree(self.tmp, ignore_errors=True)


def allow_core_dumps():
    try:
        hard = resource.getrlimit(resource.RLIMIT_CORE)[1]
        resource.setrlimit(resource.RLIMIT_CORE, (hard, hard))
    except (ValueError, OSError):
        pass


def parse_views(path):
    """list of (command, view name or None)"""
    steps = []
    with open(path) as f:
        for lineno, line in enumerate(f, 1):
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            words = line.split()
            if words[0] == "view":
                if len(words) not in (5, 7):
                    die(f"{path}:{lineno}: expected view NAME LNG LAT ZOOM [ROTATION TILT]")
                steps.append(("view " + " ".join(words[2:]), words[1]))
            else:
                steps.append((line, None))
    return steps


# scene load errors (e.g. a failed import leaves out a whole scene file, so most pixels differ)
SCENE_ERRORS = ("importer.cpp", "Scene loading failed", "Applying SceneUpdates failed",
                "Error retrieving URL", "Error loading texture", "Invalid texture data")


def check_scene_errors(exe, logpath, pos, errors, scenefail):
    """scan app log from pos for scene load errors; return new pos"""
    with open(logpath, errors="replace") as f:
        f.seek(pos)
        text = f.read()
        pos = f.tell()
    bad = [l for l in text.splitlines() if any(e in l for e in SCENE_ERRORS)]
    if bad:
        scenefail.append(exe)
        errors.append(f"{exe}: {len(bad)} scene load errors (see {logpath}), e.g.\n  {bad[0]}")
    return pos


def capture(exe, steps, outdir, test_dir, args, errors, netfail, scenefail):
    os.makedirs(outdir, exist_ok=True)
    logpath = os.path.join(outdir, "app.log")
    app = App(exe, test_dir, args.size, args.terrain3d, logpath, args.display, args.window, args.draw)
    scenepos = 0
    try:
        for cmd, name in steps:
            logpos = os.path.getsize(logpath)
            status, out = app.send(cmd)
            if status != "ok":
                errors.append(f"{exe}: {cmd}: {status} {out}")
                continue
            if name is None:
                continue
            status, out = app.send(f"wait complete {args.timeout}", timeout=args.timeout + 30)
            app.logf.flush()
            scenepos = check_scene_errors(exe, logpath, scenepos, errors, scenefail)
            if status != "ok":
                errors.append(f"{exe}: {name}: wait complete: {status}\n{out}")
            status, out = app.send("screenshot " + os.path.abspath(os.path.join(outdir, name + ".png")))
            if status != "ok":
                errors.append(f"{exe}: {name}: screenshot: {status}")
            log(f"{outdir}/{name}.png")
            # failed tile loads (e.g. network timeouts w/ cold cache) leave tiles missing in a "complete" view
            app.logf.flush()
            with open(logpath, errors="replace") as f:
                f.seek(logpos)
                failed = [l for l in f.read().splitlines() if "networkDataSource" in l and "for URL" in l]
            if failed:
                netfail[name] = netfail.get(name, 0) + len(failed)
                errors.append(f"{exe}: {name}: {len(failed)} failed tile loads (see {logpath}), e.g.\n  {failed[0]}")
    finally:
        app.close()


## comparison

def compare(name, path_a, path_b, outdir, args):
    """write side-by-side + diff image; return (differing pixels, total pixels, top regions)"""
    a = Image.open(path_a).convert("RGB")
    b = Image.open(path_b).convert("RGB")
    if a.size != b.size:
        return None
    w, h = a.size
    # differing pixel: any channel differs by more than threshold
    diff = ImageChops.difference(a, b)
    mask = Image.new("L", a.size, 0)
    for chan in diff.split():
        mask = ImageChops.lighter(mask, chan.point(lambda v: 255 if v > args.threshold else 0))
    ndiff = mask.histogram()[255]
    # diff image: dimmed grayscale of a, differing pixels in red
    dimmed = a.convert("L").point(lambda v: 128 + v//2).convert("RGB")
    red = Image.new("RGB", a.size, (255, 0, 0))
    diffimg = Image.composite(red, dimmed, mask)
    sbs = Image.new("RGB", (3*w, h), (255, 255, 255))
    sbs.paste(a, (0, 0))
    sbs.paste(b, (w, 0))
    sbs.paste(diffimg, (2*w, 0))
    sbs.save(os.path.join(outdir, name + "-cmp.png"))
    # regions: grid cells ranked by number of differing pixels
    cell = args.cell
    regions = []
    for y in range(0, h, cell):
        for x in range(0, w, cell):
            box = (x, y, min(x + cell, w), min(y + cell, h))
            n = mask.crop(box).histogram()[255]
            if n:
                regions.append((n, box))
    regions.sort(key=lambda r: -r[0])
    return ndiff, w*h, regions[:args.regions]


def base_info(wt, exe):
    """(description of base worktree revs and build time, staleness warning or None)"""
    def rev(path):
        sha = git("rev-parse", "--short=8", "HEAD", cwd=path, check=False) or "?"
        dirty = git("status", "--porcelain", "--untracked-files=no", "--ignore-submodules=all", cwd=path, check=False)
        return sha + (" (modified)" if dirty else "")
    built = os.path.getmtime(exe)
    desc = (f"base worktree {wt}: explore {rev(wt)}, tangram-es {rev(os.path.join(wt, 'tangram-es'))},"
            f" built {time.ctime(built)}")
    # sources the binary was built from, per the compiler's dependency files (incl. headers and files under
    #  folders linked to the current checkout, e.g. styluslabs/, deps/)
    deps = set()
    for root, _, files in os.walk(os.path.join(wt, BASE_BUILDDIR)):
        for name in files:
            if not name.endswith(".d"):
                continue
            with open(os.path.join(root, name), errors="replace") as f:
                text = f.read().replace("\\\n", " ")
            for line in text.splitlines():
                if ":" in line:
                    deps.update(line.split(":", 1)[1].split())
    newer = []
    for dep in deps:
        path = dep if os.path.isabs(dep) else os.path.join(wt, dep)
        try:
            mtime = os.path.getmtime(path)
        except OSError:
            continue  # removed or renamed; make would fail or rebuild
        if mtime > built:
            newer.append((mtime, dep))
    if not newer:
        return desc, None
    newer.sort(reverse=True)
    eg = ", ".join(f"{d} ({time.ctime(m)})" for m, d in newer[:3])
    return desc, (f"WARNING: base binary is older than {len(newer)} of its source files, e.g. {eg};"
                  f" rebuild w/ `shots.py base` (or make in {wt}) for a consistent baseline")


def cmd_run(args):
    steps = parse_views(args.views)
    names = [n for _, n in steps if n]
    if len(set(names)) != len(names):
        die("duplicate view names")
    exes = args.exe or [DEFAULT_EXE]
    if args.base:
        exes = [os.path.join(args.base, BASE_BUILDDIR, "ascend")] + exes
    if len(exes) > 2:
        die("at most two executables")
    for exe in exes:
        if not os.path.exists(exe):
            die(f"{exe} not found")
    labels = ["a", "b"][:len(exes)]
    for label, exe in zip(labels, exes):
        log(f"{label}: {exe} ({time.ctime(os.path.getmtime(exe))})")
    base_desc, base_warn = base_info(args.base, exes[0]) if args.base else (None, None)
    for line in (base_desc, base_warn):
        if line:
            log(line)
    errors = []
    netfail = {}  # view name: failed tile loads
    scenefail = []  # executables w/ scene load errors
    threads = []
    for label, exe in zip(labels, exes):
        test_dir = os.path.join(args.test_dir, label)
        def target(exe=exe, label=label, test_dir=test_dir):
            try:
                capture(exe, steps, os.path.join(args.out, label), test_dir, args, errors, netfail, scenefail)
            except SystemExit as e:  # die() in thread only ends the thread
                errors.append(str(e))
        t = threading.Thread(target=target)
        t.start()
        threads.append(t)
    for t in threads:
        t.join()
    report = []
    if len(exes) == 2:
        report.append(f"a: {exes[0]}\n" + (f"   {base_desc}\n" if base_desc else "")
                      + f"b: {exes[1]}\nthreshold {args.threshold}, cell {args.cell}px\n")
        if base_warn:
            report.append(base_warn + "\n")
        if scenefail:
            report.append(f"UNRELIABLE: scene load errors in {', '.join(sorted(set(scenefail)))} - rerun (see errors)\n")
        for name in names:
            pa, pb = (os.path.join(args.out, l, name + ".png") for l in labels)
            if not (os.path.exists(pa) and os.path.exists(pb)):
                report.append(f"{name}: missing screenshot")
                continue
            res = compare(name, pa, pb, args.out, args)
            if res is None:
                report.append(f"{name}: image sizes differ")
                continue
            ndiff, total, regions = res
            report.append(f"{name}: {ndiff} differing pixels ({100.0*ndiff/total:.2f}%)"
                          + (f" -> {name}-cmp.png" if ndiff else "")
                          + (f" - UNRELIABLE: {netfail[name]} failed tile loads, rerun" if name in netfail else "")
                          + (" - UNRELIABLE: scene load errors" if scenefail else ""))
            for n, (x0, y0, x1, y1) in regions:
                report.append(f"  {n:6d} px in x {x0}-{x1}, y {y0}-{y1}")
    if errors:
        report.append("\nerrors:\n" + "\n".join(errors))
    text = "\n".join(report)
    if text:
        with open(os.path.join(args.out, "report.txt"), "w") as f:
            f.write(text + "\n")
        print(text)
    return 1 if errors else 0


## baseline build

def git(*args, cwd=".", check=True):
    res = subprocess.run(["git"] + list(args), cwd=cwd, capture_output=True, text=True)
    if check and res.returncode != 0:
        die(f"git {' '.join(args)} (in {cwd}): {res.stderr.strip()}")
    return res.stdout.strip()


def gitlinks(repo, rev):
    """{path: commit} of submodules recorded at rev"""
    links = {}
    for line in git("ls-tree", "-r", rev, cwd=repo).splitlines():
        meta, path = line.split("\t", 1)
        mode, kind, sha = meta.split()
        if kind == "commit":
            links[path] = sha
    return links


def worktree_checkout(repo, wt, rev):
    """create worktree of repo at wt (or update it) w/ detached HEAD at rev"""
    sha = git("rev-parse", "--verify", rev + "^{commit}", cwd=repo)
    if os.path.exists(os.path.join(wt, ".git")):
        if git("status", "--porcelain", "--untracked-files=no", "--ignore-submodules=all", cwd=wt):
            die(f"{wt} has local changes")
        git("checkout", "-q", "--detach", sha, cwd=wt)
    else:
        if os.path.isdir(wt) and not os.listdir(wt):
            os.rmdir(wt)  # empty submodule folder from parent worktree
        git("worktree", "add", "-q", "--detach", os.path.abspath(wt), sha, cwd=repo)
    return sha


def link_submodules(repo, wt, rev, skip=()):
    """replace (empty) submodule folders in worktree wt w/ symlinks to repo's checkouts; warn if commits differ"""
    for path, sha in gitlinks(wt, "HEAD").items():
        if path in skip:
            continue
        src = os.path.abspath(os.path.join(repo, path))
        dst = os.path.join(wt, path)
        if os.path.islink(dst):
            os.unlink(dst)
        elif os.path.isdir(dst):
            if os.listdir(dst):
                continue  # checked out some other way
            os.rmdir(dst)
        os.symlink(src, dst)
        head = git("rev-parse", "HEAD", cwd=src, check=False)
        if head != sha:
            log(f"warning: {dst} -> {src} is at {head[:8]}, {rev} records {sha[:8]}")


def cmd_base(args):
    if not os.path.exists("tangram-es/core") or not os.path.exists("Makefile"):
        die("run from the styluslabs/maps root")
    wt = args.worktree
    sha = worktree_checkout(".", wt, args.rev)
    log(f"{wt}: {sha[:8]} ({args.rev})")
    # tangram-es: its own worktree, at given rev or the current checkout's HEAD (the gitlink in the maps repo
    #  is often behind)
    trev = args.tangram_rev or git("rev-parse", "HEAD", cwd="tangram-es")
    tsha = worktree_checkout("tangram-es", os.path.join(wt, "tangram-es"), trev)
    log(f"{wt}/tangram-es: {tsha[:8]} ({args.tangram_rev or 'tangram-es HEAD'})")
    link_submodules("tangram-es", os.path.join(wt, "tangram-es"), trev)
    # other submodules (third-party deps, assets/shared) and untracked folders the build uses are linked to
    #  the current checkout; styluslabs libs come from the (untracked) styluslabs symlink if present (see
    #  make/shared.mk)
    # testing is linked too, so the bench replay can be built and run in the worktree (against its tangram):
    #  cd <worktree> && make -f testing/bench.mk && testing/bench/bench.py ...
    skip = ["tangram-es"]
    if os.path.lexists("styluslabs"):  # used by the build instead of these submodules
        skip += ["deps/" + d for d in os.listdir("styluslabs") if os.path.isdir(os.path.join("deps", d))]
    link_submodules(".", wt, args.rev, skip=skip)
    for extra in ("styluslabs",):
        dst = os.path.join(wt, extra)
        if os.path.lexists(extra) and not os.path.lexists(dst):
            os.symlink(os.path.realpath(extra), dst)
    jobs = str(args.jobs or os.cpu_count() or 2)
    cmd = ["make", "-j" + jobs, "DEBUG=0", "BUILDDIR=" + BASE_BUILDDIR]
    log(f"+ (cd {wt} && {' '.join(cmd)})")
    res = subprocess.run(cmd, cwd=wt, stdout=subprocess.DEVNULL if not args.verbose else None)
    if res.returncode != 0:
        die("build failed")
    log(f"built {os.path.join(wt, BASE_BUILDDIR, 'ascend')}")
    return 0


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    r = sub.add_parser("run", help="screenshots w/ one or two executables, compare")
    r.add_argument("views")
    r.add_argument("exe", nargs="*", help=f"executables (default {DEFAULT_EXE})")
    r.add_argument("--out", required=True)
    r.add_argument("--base", nargs="?", const=DEFAULT_WORKTREE,
                   help=f"use executable from `shots.py base` worktree (default {DEFAULT_WORKTREE}) as a")
    r.add_argument("--size", default="1600x1000", help="Xvfb screen size; window is half width x 0.9 height")
    r.add_argument("--terrain3d", action="store_true", help="enable 3D terrain (default off, w/o prompt)")
    r.add_argument("--draw", action="store_true", help="draw every frame (default: only frames for screenshots;"
                   " app's `draw off`)")
    r.add_argument("--display", help="run on this X display (e.g. :0, GPU GL) instead of Xvfb (llvmpipe)")
    r.add_argument("--window", help="window size WxH in px (default half screen width x 0.9 height); w/ --display :0"
                   " (3840x2400, pixel scale 2.03), 1707x1920 gives the same map as Xvfb's default (800x900, 0.95)")
    r.add_argument("--timeout", type=float, default=60, help="secs for wait complete")
    r.add_argument("--test-dir", default="build/shots",
                   help="parent of test folders (a/, b/; only tile cache is kept between runs)")
    r.add_argument("--threshold", type=int, default=8, help="max channel difference for equal pixels")
    r.add_argument("--cell", type=int, default=50, help="region size in pixels")
    r.add_argument("--regions", type=int, default=5, help="number of regions to list per view")
    b = sub.add_parser("base", help="build baseline in git worktree")
    b.add_argument("--rev", default="HEAD", help="maps repo rev (default HEAD)")
    b.add_argument("--tangram-rev", help="tangram-es rev (default: HEAD of current tangram-es checkout)")
    b.add_argument("--worktree", default=DEFAULT_WORKTREE)
    b.add_argument("--jobs", type=int)
    b.add_argument("--verbose", action="store_true", help="show compiler output")
    args = ap.parse_args()
    if not os.path.exists("tangram-es") or not os.path.exists("assets"):
        die("run from the styluslabs/maps root")
    sys.exit(cmd_run(args) if args.cmd == "run" else cmd_base(args))


if __name__ == "__main__":
    main()
