#!/usr/bin/env python3
"""HTTP/CONNECT proxy adding one-way latency (each direction) and a shared downstream/upstream bandwidth cap.
usage: netshape.py <port> <latency_ms> <down_kbit> <up_kbit> [pause_file]
Forwarding stalls while pause_file exists."""
import asyncio, os, sys, time

PORT = int(sys.argv[1]); LAT = float(sys.argv[2])/1000
DOWN = float(sys.argv[3])*1000/8; UP = float(sys.argv[4])*1000/8  # bytes/sec
PAUSE = sys.argv[5] if len(sys.argv) > 5 else None

class Link:
    """shared serialization: each chunk occupies the link for len/rate secs"""
    def __init__(self, rate): self.rate = rate; self.free_at = 0.0
    def reserve(self, n):
        now = time.monotonic()
        start = max(now, self.free_at)
        self.free_at = start + n/self.rate
        return self.free_at  # time last byte leaves the link

down_link, up_link = Link(DOWN), Link(UP)

async def pipe(reader, writer, link):
    q = asyncio.Queue()
    async def rx():
        try:
            while True:
                data = await reader.read(16384)
                if not data: break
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
            await asyncio.sleep(2*LAT)  # TCP handshake through slow link
            cwriter.write(b"HTTP/1.1 200 Connection established\r\n\r\n")
            await cwriter.drain()
        else:
            hostport = target.split("/")[2]
            host, port = hostport.rsplit(":", 1) if ":" in hostport else (hostport, "80")
            sreader, swriter = await asyncio.open_connection(host, int(port))
            swriter.write(head)
    except Exception:
        cwriter.close(); return
    await asyncio.gather(pipe(creader, swriter, up_link), pipe(sreader, cwriter, down_link))

async def main():
    server = await asyncio.start_server(handle, "127.0.0.1", PORT)
    async with server:
        await server.serve_forever()

asyncio.run(main())
