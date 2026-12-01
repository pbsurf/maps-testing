# Measurement patches

Instrumentation used for the tile request experiments (2026-11-26..28, see `~/maps/HANDOFF-tiles.md`), removed
from the app and tangram-es afterwards. Apply to a build used only for measurement.

- `tangram-es-measurement.patch` (base tangram-es `a51109c28`, i.e. with aedd2085 "leave dropped requests running",
  since reverted - needs adapting to current code):
  - `UrlStats` counters in `Platform` / `UrlClient` (requests, canceled before/after sent, detached, bytes,
    connections opened, repeated URLs w/ `UrlClient::Options::trackUrls`)
  - per-request timing log (`UrlClient::Options::timingLog`, one line per request: queue, connect, TLS, first
    byte, total, bytes, outcome, active/detached requests at start)
  - `TileSource::dropStats` (data loaded for dropped tiles, reused while loading or later) and
    `TileManager::getWantedTiles()` (tiles wanted for the view, used for nonfinal area)
  - `NETEXP_*` env switches: `NETEXP_NODETACH`, `NETEXP_FIFO`, `NETEXP_NOABORT` (aedd2085 parts off),
    `NETEXP_MAXACTIVE=<n>` (UrlClient max requests in flight)
- `tangram-es-tiletiming.patch` (base tangram-es `a5f21d814`, 2026-12-01): env `TILETIMING=1` prints a `TT` line
  per completed tile task to stderr: source, tile, visible, frames and ms from dispatch until data done (own
  source, first raster), build start, build duration, picked up by TileManager; `q` = worker queue length at
  build start. Analysis: per source p50/p90 of each phase (2026-12-01 session used a small Python script)
- `explore-measurement.patch` (base explore `df638d0`):
  - automation `netstats [reset]` (above counters), `blank mark` (pauses: per pause secs until clear / final /
    settled), nonfinal area (not covered by a tile wanted for the view) in `blank` reports
  - `ASCEND_URL_TIMING=<file>` env -> timing log (linuxmain.cpp)

Without the patches `replay.sh` still runs and reports blank area (`blank start|stop` is on master); `blank mark`,
`netstats` and `urltiming.txt` produce nothing. Scripts using their output: `analyze.sh`, `urltiming.py`,
`summarize.sh` (net columns).

Note: the request queue that replaced aedd2085 is `Platform::maxUrlRequestsInFlight` (config
`storage.max_requests_in_flight`); with the patches, `NETEXP_MAXACTIVE` emulated it inside UrlClient (FIFO unless
priorities are used: newest-first comes from `HttpOptions::priority`).
