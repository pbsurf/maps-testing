# Blank area (missing tiles) measurement

Measures how much of the map view is blank (no drawn tile, incl. proxies) while panning and zooming. See
`../../../HANDOFF-tiles.md` for results and background.

## Metric

`blankFractions()` (`app/src/automation.cpp`) samples a 32x32 grid of ground points in the view (sky excluded) and checks whether
any tile drawn this frame (incl. proxies) covers each point, per tile source. Blank fraction is integrated over
time: *blank screen-secs*. Reported for the base map source (`osm`).

**Measurement patches:** nonfinal area, `blank mark` (pauses), `netstats`, `drop_*` and the per-request timing log
below come from `patches/` (removed from the app and tangram-es after the 2026-11 request experiments; see
`patches/README.md`). Without them only blank area is reported.

Also measured: *nonfinal* area, not covered by a drawn tile wanted for the current view
(`TileManager::getWantedTiles()`), i.e. blank or covered only by proxies (parents/children) - catches late tiles for
the current view that blank area misses because a proxy covers them.

Automation command `blank start|mark|stop|now` (`stop` prints elapsed, frames, last_visible_loading and per source
blank_secs, peak, last_blank, current, nonfinal_secs, last_nonfinal). `mark` starts a pause (`replay.sh`: after each
gesture command returns, so ~50-100 ms after the gesture ends, plus fling); `stop` then prints per pause: `pause
<i> at <t> len <secs> settled <secs>` (map state complete and no tile tasks in flight) and per source `pause <i>
src <name> clear <secs> final <secs> ...` (secs from mark until blank / nonfinal area reached 0 and stayed there;
-1: not before the pause ended), blank_secs and nonfinal_secs within the pause, end_blank and end_nonfinal
(fractions when the pause ended). The last pause ends at `blank stop`, after `wait complete`.

`netstats` also reports `drop_*`: tile data loaded after its tile was dropped (request left running by
`TileTask::release()`), and how often it was needed again - DataTask reused while loading (`drop_reused_task`) or
later from cache (`drop_reused_later`); loaded minus reused later is wasted (within the run).

## Replay

`replay.sh <exe> <outdir> <proxy port> [--config.path value ...]` drives the app (UI automation, Xvfb) with
gestures based on recorded manual input: mouse wheel zoom ~7 levels/s (41 steps in 0.4 s = 2.9 levels out),
0.23 s / 480 px flings, 1-1.5 s pauses; three segments (Lyon z14, Grenoble z10, Marseille z15), each starting
from a fully loaded view.

Frames are not drawn (app's `draw off`; `DRAW=1` to draw): the blank metric checks tile coverage, not pixels, and
the 3D terrain depth pass still runs. Under Xvfb ~35-45 fps instead of ~3 (llvmpipe); results in
`../../../HANDOFF-tiles.md` before 2026-12-01 were measured w/ drawing, i.e. at a few fps w/ rendering taking CPU
from tile building.

Environment:
- `WARM=<cache dir>`: copy this tile cache (folder w/ `*.mbtiles`) into a fresh test folder per run (disk
  cache warm, memory cold)
- `NET=off`: no network (proxy on closed port; requests fail immediately). Default: `netshape.py` proxy w/
  50 ms one-way latency, 8 Mbit/s down (live servers - noisy, use only w/ cold cache)
- `TESTDIR=<dir>`: persistent test folder (to build a warm cache)
- `NETSHAPE="<one-way ms> <down kbit/s> <up kbit/s> [netshape.py options]"`: `netshape.py` link (default
  `50 8000 2000`, a mobile-like link); the dev VM's real link to the live servers: `NETSHAPE="13.5 150000 20000"`
  (see below)
- `SEGMENTS="<name> ..."`: run only these segments (e.g. `lyon14`)
- `NET=direct`: live servers w/o `netshape.py` (real network)
- `SCENE_UPDATES="<path>=<value> ..."`: scene updates before the segments, e.g. live base map over HTTPS + HTTP/2:
  `SCENE_UPDATES="sources.osm.url=https://tiles.styluslabs.com/v1/{z}/{x}/{y}"` plus `--storage.http_version 2`

Each run also writes `urltiming.txt` (UrlClient per-request timing log, `ASCEND_URL_TIMING`): queue, connect, time
to first byte, transfer, bytes, outcome (ok, detached_ok, aborted, canceled_queued), active and detached requests
at start.

- `TILES=<store.sqlite>`: serve tiles from `tileserver.py` (local, plain HTTP, simulated server time matching the live
  server: mostly 4-16 ms, 15% 30-110 ms)
  through `netshape.py` instead of the live servers (cold app cache, no live network: repeatable). The replay
  points `sources.osm.url` and `sources.elevation.url` at it. `TILES_RECORD=1` fetches tiles missing from the
  store from the live servers (few persistent connections) and adds them; without it, missing tiles get 404
  (`srv misses`). Store used so far: `~/maps/testdata/replay-tiles/store.sqlite` (2026-11-26, ~680 tiles,
  58 MB; recorded w/ one pass each of the old and new request cancellation - a few misses per run remain; more
  recording passes 2026-11-28 at `NETSHAPE="13.5 25000 5000"` and `"13.5 150000 20000"`, full and Lyon-only).

`results.txt` also gets per segment: `net` lines (app URL request counters, automation `netstats`) and, w/
`TILES`, `srv` lines (tile server: requests, accepted connections, misses, aborted).

`netshape.py` models TCP flow control (reads at most ~1 RTT ahead of the shared link) and slow start per connection
(initial window 10 segments, doubling per RTT, reset after idle), drops a response when the client closes the
connection (aborted request), and charges new connections a TCP handshake (1 RTT + 10 ms; `--tls` adds 1 RTT).
Before 2026-11-26 it kept downloading and charging aborted responses, and read ahead without limit; until
2026-11-28 it had no slow start, charged plain HTTP connections a TLS handshake too, and `tileserver.py` used a fixed
30 ms server time.

Live measurements (2026-11-28, dev VM -> tiles.styluslabs.com, plain HTTP, `NET=direct`, Lyon segment, per-request
timing log): connect (DNS + TCP) p50 33-52 ms; time to first byte on reused connections p50 34-41 ms, p90 77-91 ms
(RTT ~27 ms); transfer of ~150 KB tiles p50 70-81 ms, i.e. 15-19 Mbit/s per request (slow start); aggregate
download in busy 100 ms bins median 55-70 Mbit/s, peaks 150-220 Mbit/s. All tile requests finished before the last
gesture ended; time to final view (0.4-0.9 s) was tile building. Matching link: `NETSHAPE="13.5 150000 20000"`.
Simulated with it (`TILES`, same segment): aggregate p50 40-54, p90 101-122, max 158-184 Mbit/s; transfer p50
86-91 ms (14-16 Mbit/s per request); first byte on reused connections p50 46-50 ms, p90 69-105 ms - i.e. ~10 ms
slower than live per request (proxy and server overhead on 2 cores), otherwise matching. Note `urltiming.txt`
connect times are ~0 through the proxy (handshake cost shows up in time to first byte instead).

Live servers + many aborted HTTP/1.1 requests (each closes its connection): after a few runs, connecting from the
dev VM took 2-5 s (SYN retries, even w/ plain curl) for a few minutes, and runs of every variant timed out. Use
`TILES` for comparisons involving request cancellation.

Use a warm cache + `NET=off` (or `TILES`) for comparisons; live network noise (timeouts, stalls) is much larger than the
differences between variants. Run one app at a time (2 cores) and check nothing else is running (an orphaned
`ascend` under Xvfb skewed results by ~20%).

Building a warm cache:
```sh
TESTDIR=/tmp/warm testing/blank/replay.sh build/Release/ascend /tmp/w1 18300 --tile_cover_levels 3
# repeat w/ other variants, then:
cp -r /tmp/warm/cache /tmp/warmcache
# tiles requested and canceled during gestures before a response arrived are not cached; fetch the ones an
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
