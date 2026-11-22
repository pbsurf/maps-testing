# Blank area (missing tiles) measurement

Measures how much of the map view is blank (no drawn tile, incl. proxies) while panning and zooming. See
`../../../HANDOFF-tiles.md` for results and background.

## Metric

`blankFractions()` (`app/src/automation.cpp`) samples a 32x32 grid of ground points in the view (sky excluded) and checks whether
any tile drawn this frame (incl. proxies) covers each point, per tile source. Blank fraction is integrated over
time: *blank screen-secs*. Reported for the base map source (`osm`).

Automation command `blank start|stop|now` (`stop` prints elapsed, frames, last_visible_loading and per source
blank_secs, peak, last_blank, current).

## Replay

`replay.sh <exe> <outdir> <proxy port> [--config.path value ...]` drives the app (UI automation, Xvfb) with
gestures based on recorded manual input: mouse wheel zoom ~7 levels/s (41 steps in 0.4 s = 2.9 levels out),
0.23 s / 480 px flings, 1-1.5 s pauses; three segments (Lyon z14, Grenoble z10, Marseille z15), each starting
from a fully loaded view.

Environment:
- `WARM=<cache dir>`: copy this tile cache (folder w/ `*.mbtiles`) into a fresh test folder per run (disk
  cache warm, memory cold)
- `NET=off`: no network (proxy on closed port; requests fail immediately). Default: `netshape.py` proxy w/
  50 ms one-way latency, 8 Mbit/s down (live servers - noisy, use only w/ cold cache)
- `TESTDIR=<dir>`: persistent test folder (to build a warm cache)

Use a warm cache + `NET=off` for comparisons; live network noise (timeouts, stalls) is much larger than the
differences between variants. Run one app at a time (2 cores) and check nothing else is running (an orphaned
`ascend` under Xvfb skewed results by ~20%).

Building a warm cache:
```sh
TESTDIR=/tmp/warm testing/blank/replay.sh build/Release/ascend /tmp/w1 18300 --tile_cover_levels 3
# repeat w/ other variants, then:
cp -r /tmp/warm/cache /tmp/warmcache
# tiles requested and canceled during gestures are never cached (requests are aborted); fetch the ones an
#  offline run reports as failed:
WARM=/tmp/warmcache NET=off testing/blank/replay.sh build/Release/ascend /tmp/r1 0
testing/blank/fillcache.sh /tmp/warmcache /tmp/r1/app.log
```

Comparing:
```sh
for r in 1 2 3; do
  WARM=/tmp/warmcache NET=off testing/blank/replay.sh build/Release/ascend /tmp/rp/off-$r 0 --tile_cover_levels 0
  WARM=/tmp/warmcache NET=off testing/blank/replay.sh build/Release/ascend /tmp/rp/on-$r 0
done
testing/blank/summarize.sh /tmp/rp/*
```

Run-to-run spread is ~10% within a session, ~20% between sessions; interleave variants and use >= 3 runs.
