#!/usr/bin/env python3
"""Local tile server for repeatable replays (no live network): serves base map and elevation tiles from a store
(SQLite), optionally recording missing tiles from the live servers.
usage: tileserver.py <port> <store.sqlite> [--record] [--delay ms]
  --record: fetch missing tiles from upstream (few persistent connections) and add them to the store; otherwise
            missing tiles get 404 (counted as misses)
  --delay:  fixed simulated server time per request; default: random, matching live tiles.styluslabs.com
            (2026-11-28, cached tiles: time to first byte on reused connections minus RTT): 85% 4-16 ms (1-8 ms
            here, compensating for proxy and server overhead), 15% 30-110 ms, 0.3% 1 s
Paths: /osm/{z}/{x}/{y} (tiles.styluslabs.com), /elev/{z}/{y}/{x} (arcgis elevation); plain HTTP/1.1 w/
keep-alive. Absolute URIs (requests via HTTP proxy, e.g. netshape.py) are accepted.
GET /_stats[?reset]: requests, connections (accepted TCP connections), misses, aborted (client closed before
response was sent), record fetches; since last reset."""
import asyncio, http.client, queue, random, sqlite3, sys, threading, time

UPSTREAM = {
    "osm": ("tiles.styluslabs.com", True, "/v1/{z}/{x}/{y}", {"X-Hide-Encoding": "yes"}),
    "elev": ("elevation3d.arcgis.com", True,
             "/arcgis/rest/services/WorldElevation3D/Terrain3D/ImageServer/tile/{z}/{y}/{x}", {}),
}

PORT = int(sys.argv[1]); STORE = sys.argv[2]
RECORD = "--record" in sys.argv
DELAY = float(sys.argv[sys.argv.index("--delay") + 1])/1000 if "--delay" in sys.argv else None
rng = random.Random(1)

def server_time():
    if DELAY is not None: return DELAY
    u = rng.random()
    if u < 0.003: return 1.0
    if u < 0.153: return rng.uniform(0.030, 0.110)
    return rng.uniform(0.001, 0.008)  # live: 4-16 ms; proxy + server overhead here (Python, 2 cores) adds ~10 ms

db = sqlite3.connect(STORE, check_same_thread=False)
db.execute("CREATE TABLE IF NOT EXISTS tiles (path TEXT PRIMARY KEY, status INTEGER, ctype TEXT, body BLOB)")
dblock = threading.Lock()
STATS = ["requests", "connections", "misses", "aborted", "fetched", "fetch_errors"]
stats = dict.fromkeys(STATS, 0)

def lookup(path):
    with dblock:
        return db.execute("SELECT status, ctype, body FROM tiles WHERE path = ?", (path,)).fetchone()

# record mode: worker threads w/ one persistent connection per upstream host each
fetchq = queue.Queue()
def fetch_worker():
    conns = {}
    while True:
        path, fut, loop = fetchq.get()
        res = None
        try:
            src, z, a, b = path.strip("/").split("/")
            host, tls, tmpl, hdrs = UPSTREAM[src]
            upath = tmpl.format(z=z, x=a, y=b) if src == "osm" else tmpl.format(z=z, y=a, x=b)
            for attempt in range(2):  # retry once w/ new connection (server closed keep-alive connection)
                conn = conns.get(host)
                if not conn:
                    conn = conns[host] = (http.client.HTTPSConnection if tls else http.client.HTTPConnection)(
                        host, timeout=30)
                try:
                    conn.request("GET", upath, headers=dict(hdrs, **{"User-Agent": "tileserver-test"}))
                    r = conn.getresponse()
                    body = r.read()
                    res = (r.status, r.getheader("Content-Type", "application/octet-stream"), body)
                    break
                except Exception:
                    conn.close(); conns.pop(host, None)
            if res and res[0] < 500:
                with dblock:
                    db.execute("REPLACE INTO tiles VALUES (?, ?, ?, ?)", (path,) + res)
                    db.commit()
                stats["fetched"] += 1
            else:
                stats["fetch_errors"] += 1
        except Exception:
            stats["fetch_errors"] += 1
        loop.call_soon_threadsafe(fut.set_result, res)

if RECORD:
    for _ in range(6):
        threading.Thread(target=fetch_worker, daemon=True).start()

async def get_tile(path):
    row = lookup(path)
    if row or not RECORD:
        return row
    loop = asyncio.get_running_loop()
    fut = loop.create_future()
    fetchq.put((path, fut, loop))
    return await fut

def response(status, ctype, body):
    reason = {200: "OK", 204: "No Content", 404: "Not Found"}.get(status, "Status")
    return (f"HTTP/1.1 {status} {reason}\r\nContent-Type: {ctype}\r\nContent-Length: {len(body)}\r\n"
            f"Connection: keep-alive\r\n\r\n").encode() + body

async def handle(reader, writer):
    stats["connections"] += 1
    try:
        while True:
            try:
                head = await reader.readuntil(b"\r\n\r\n")
            except Exception:
                break
            target = head.split(b"\r\n", 1)[0].decode().split(" ")[1]
            if target.startswith("http://"):
                target = "/" + target.split("/", 3)[3]
            if target.startswith("/_stats"):
                body = "".join(f"{k} {stats[k]}\n" for k in STATS).encode()
                if "reset" in target:
                    for k in STATS: stats[k] = 0
                writer.write(response(200, "text/plain", body))
                await writer.drain()
                continue
            stats["requests"] += 1
            t0 = time.monotonic()
            row = await get_tile(target.split("?")[0])
            await asyncio.sleep(max(0, server_time() - (time.monotonic() - t0)))
            if reader.at_eof():  # client closed connection (aborted request)
                stats["aborted"] += 1
                break
            if not row:
                stats["misses"] += 1
                row = (404, "text/plain", b"")
            writer.write(response(*row))
            await writer.drain()
    except Exception:
        pass
    finally:
        try: writer.close()
        except Exception: pass

async def main():
    server = await asyncio.start_server(handle, "127.0.0.1", PORT)
    async with server:
        await server.serve_forever()

asyncio.run(main())
