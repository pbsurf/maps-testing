#!/usr/bin/env python3
"""HTTP/CONNECT proxy adding one-way latency (each direction), a shared downstream/upstream bandwidth cap and TCP
slow start per connection.
usage: netshape.py <port> <latency_ms> <down_kbit> <up_kbit> [pause_file] [--initcwnd segs] [--tls] [--connect-ms ms]
Forwarding stalls while pause_file exists.
- new connections are charged a TCP handshake (1 RTT) plus --connect-ms (DNS etc.; default 10); --tls adds a TLS 1.3
  handshake (1 RTT) for plain HTTP standing in for HTTPS (the live base map server, tiles.styluslabs.com, is plain
  HTTP)
- slow start (downstream): a connection sends at most cwnd bytes per RTT; cwnd starts at --initcwnd segments
  (default 10, i.e. 14.6 KB; 0: no slow start), doubles each RTT, and is reset after the connection is idle for
  max(200 ms, RTT) (Linux tcp_slow_start_after_idle)
- like TCP flow control, data is only read from the sender about one round trip ahead of the (shared) link, and a
  response is dropped when the client closes the connection (aborted request), so only data in flight is wasted
Defaults match live measurements from the dev VM (2026-11-28, testing/blank/README.md) w/
  netshape.py <port> 13.5 150000 20000"""
import asyncio, os, sys, time

opts = {"--initcwnd": "10", "--connect-ms": "10"}
flags = set()
pos = []
argv = sys.argv[1:]
while argv:
    a = argv.pop(0)
    if a in opts: opts[a] = argv.pop(0)
    elif a.startswith("--"): flags.add(a)
    else: pos.append(a)
PORT = int(pos[0]); LAT = float(pos[1])/1000
DOWN = float(pos[2])*1000/8; UP = float(pos[3])*1000/8  # bytes/sec
PAUSE = pos[4] if len(pos) > 4 else None
INITCWND = int(opts["--initcwnd"])*1460
CONNECT = 2*LAT + float(opts["--connect-ms"])/1000 + (2*LAT if "--tls" in flags else 0)
RTT = 2*LAT
IDLE_RESET = max(0.2, RTT)

class Link:
    """shared serialization: each chunk occupies the link for len/rate secs"""
    def __init__(self, rate): self.rate = rate; self.free_at = 0.0
    def reserve(self, n):
        now = time.monotonic()
        start = max(now, self.free_at)
        self.free_at = start + n/self.rate
        return self.free_at  # time last byte leaves the link

down_link, up_link = Link(DOWN), Link(UP)

async def pipe(reader, writer, link, slow_start):
    q = asyncio.Queue()
    async def rx():
        cwnd, win_start, win_sent, last_send = INITCWND, 0.0, 0, 0.0
        try:
            while True:
                # flow control: keep at most ~1 RTT of data reserved ahead on the link
                while link.free_at - time.monotonic() > RTT:
                    await asyncio.sleep(link.free_at - time.monotonic() - RTT)
                data = await reader.read(16384)
                if not data: break
                if slow_start and INITCWND > 0:
                    now = time.monotonic()
                    if now - last_send > IDLE_RESET:  # idle (e.g. between keep-alive requests): restart
                        cwnd, win_start, win_sent = INITCWND, now, 0
                    while data:
                        if win_sent >= cwnd:  # window full: wait for acks of this round
                            wait = win_start + RTT - time.monotonic()
                            if wait > 0: await asyncio.sleep(wait)
                            cwnd *= 2; win_start = time.monotonic(); win_sent = 0
                        n = min(len(data), cwnd - win_sent)
                        q.put_nowait((link.reserve(n) + LAT, data[:n]))
                        win_sent += n; data = data[n:]
                    last_send = time.monotonic()
                else:
                    q.put_nowait((link.reserve(len(data)) + LAT, data))
        except Exception:
            pass
        q.put_nowait(None)
    async def tx():
        try:
            while True:
                item = await q.get()
                if item is None: break
                due, data = item
                delay = due - time.monotonic()
                if delay > 0: await asyncio.sleep(delay)
                while PAUSE and os.path.exists(PAUSE):
                    await asyncio.sleep(0.05)
                writer.write(data)
                await writer.drain()
        except Exception:
            pass
        finally:
            try: writer.close()
            except Exception: pass
    await asyncio.gather(rx(), tx())

async def handle(creader, cwriter):
    try:
        head = await creader.readuntil(b"\r\n\r\n")
    except Exception:
        cwriter.close(); return
    line = head.split(b"\r\n", 1)[0].decode()
    method, target, _ = line.split(" ", 2)
    try:
        if method == "CONNECT":
            host, port = target.rsplit(":", 1)
            sreader, swriter = await asyncio.open_connection(host, int(port))
            await asyncio.sleep(2*LAT + float(opts["--connect-ms"])/1000)  # TCP handshake (TLS goes through tunnel)
            cwriter.write(b"HTTP/1.1 200 Connection established\r\n\r\n")
            await cwriter.drain()
        else:
            hostport = target.split("/")[2]
            host, port = hostport.rsplit(":", 1) if ":" in hostport else (hostport, "80")
            sreader, swriter = await asyncio.open_connection(host, int(port))
            await asyncio.sleep(CONNECT)
            swriter.write(head)
    except Exception:
        cwriter.close(); return
    down = asyncio.ensure_future(pipe(sreader, cwriter, down_link, True))
    await pipe(creader, swriter, up_link, False)  # ends when client closes connection (or server closes, see below)
    down.cancel()  # drop rest of response (server closing ends down pipe, which closes client connection)
    try: await down
    except asyncio.CancelledError: pass
    try: swriter.close()
    except Exception: pass

async def main():
    server = await asyncio.start_server(handle, "127.0.0.1", PORT)
    async with server:
        await server.serve_forever()

asyncio.run(main())
