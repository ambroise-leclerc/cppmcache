#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Ambroise Leclerc
"""Times what one request to a cache server costs, step by step, with plain sockets.

    tools/probe_remote_latency.py [--url http://host:port] [--repeat N]

A server that is not the test one must answer 404 to the missing blob and accept a PUT without
credentials, with a Content-Length: the probe stops at any other answer. Without --url it starts tests/integration/CacheServer.py on a free port. For each shape of
traffic that cppmcache produces, it prints the median and the largest time of N repetitions:

    connect     TCP connect to the server;
    connect xN  with --threads N: the mean time of a connection when N threads connect at once;
    get 404     a GET of a missing blob on a new connection, from the request to the end of the answer;
    put         a PUT of 4 KiB on a new connection;
    keep-alive  a GET of a missing blob on a connection that has just served one;
    pipelined   three GETs sent back to back on one connection, from the first byte sent to the last
                answer received;
    close       closing a connection, as the client does after each compilation.

It exists to find where time goes when a platform is slower than the others (a Windows runner
spent about 220 ms per compilation in the remote phase, against 80-140 ms on Linux and macOS for a
whole build): a step that costs the delay of a delayed acknowledgement (40 ms on Linux, 200 ms on
Windows) shows a Nagle's algorithm interaction.
"""

from __future__ import annotations

import argparse
import hashlib
import socket
import statistics
import subprocess
import sys
import time
from pathlib import Path
from urllib.parse import urlsplit

SERVER = Path(__file__).resolve().parent.parent / "tests" / "integration" / "CacheServer.py"


def request(method: str, path: str, host: str, body: bytes = b"") -> bytes:
    head = f"{method} {path} HTTP/1.1\r\nHost: {host}\r\nUser-Agent: probe\r\nContent-Length: {len(body)}\r\n\r\n"
    return head.encode() + body


def read_response(connection: socket.socket, buffer: bytearray, expected: range) -> None:
    """Reads one response with a Content-Length (the test server's) and leaves what follows in the buffer.

    The status must be in `expected`, and a chunked body is refused: a response that is not what
    the step is named for would be timed as if it were."""
    while b"\r\n\r\n" not in buffer:
        piece = connection.recv(65536)
        if not piece:
            raise ConnectionError("closed before the end of the headers")
        buffer += piece
    head, _, rest = bytes(buffer).partition(b"\r\n\r\n")
    lines = head.split(b"\r\n")
    status = int(lines[0].split()[1])
    if status not in expected:
        raise SystemExit(f"the server answered {status}, expected {expected.start} to {expected.stop - 1}: {lines[0].decode(errors='replace')}")
    length = 0
    for line in lines[1:]:
        name, _, value = line.partition(b":")
        if name.strip().lower() == b"content-length":
            length = int(value)
        elif name.strip().lower() == b"transfer-encoding" and b"chunked" in value.lower():
            raise SystemExit("the server answers with chunked bodies, which this probe does not decode")
    while len(rest) < length:
        piece = connection.recv(65536)
        if not piece:
            raise ConnectionError("closed before the end of the body")
        rest += piece
    buffer[:] = rest[length:]


def timed(action) -> float:
    start = time.perf_counter()
    action()
    return (time.perf_counter() - start) * 1000


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--url", help="the server to probe (default: a test server of this repository)")
    parser.add_argument("--repeat", type=int, default=50)
    parser.add_argument("--threads", type=int, default=1, help="also time connections made by this many threads at once (a parallel build)")
    parser.add_argument("--no-delay", dest="no_delay", action="store_true", default=True, help="TCP_NODELAY on the probe's sockets (the default; as cppmcache)")
    parser.add_argument("--delay", dest="no_delay", action="store_false", help="leave Nagle's algorithm on, on the probe's sockets")
    args = parser.parse_args()

    server = None
    url = args.url
    if url is None:
        server = subprocess.Popen([sys.executable, str(SERVER), "--serve"], stdout=subprocess.PIPE, text=True)
        assert server.stdout is not None
        url = server.stdout.readline().strip()
    parts = urlsplit(url)
    host, port = parts.hostname or "127.0.0.1", parts.port or 80
    authority = f"{host}:{port}"
    results: dict[str, list[float]] = {}

    def connect() -> socket.socket:
        connection = socket.create_connection((host, port), timeout=10)
        if args.no_delay:
            connection.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        return connection

    blob = bytes(range(256)) * 16
    digest = hashlib.sha256(blob).hexdigest()
    missing = "/cas/" + "0" * 64
    try:
        for _ in range(args.repeat):
            connections = []
            results.setdefault("connect", []).append(timed(lambda: connections.append(connect())))
            connection = connections[0]
            buffer = bytearray()

            def get_missing() -> None:
                connection.sendall(request("GET", missing, authority))
                read_response(connection, buffer, range(404, 405))

            results.setdefault("get 404", []).append(timed(get_missing))
            results.setdefault("keep-alive", []).append(timed(get_missing))

            def pipelined() -> None:
                # One send per request, as the client writes a pipelined batch: with Nagle's algorithm on,
                # the second small write waits for the acknowledgement of the first.
                for _ in range(3):
                    connection.sendall(request("GET", missing, authority))
                for _ in range(3):
                    read_response(connection, buffer, range(404, 405))

            results.setdefault("pipelined", []).append(timed(pipelined))
            results.setdefault("close", []).append(timed(connection.close))

            fresh = connect()
            buffer = bytearray()

            def put() -> None:
                fresh.sendall(request("PUT", "/cas/" + digest, authority, blob))
                read_response(fresh, buffer, range(200, 300))

            results.setdefault("put", []).append(timed(put))
            fresh.close()
        if args.threads > 1:
            def burst() -> None:
                for _ in range(args.repeat // args.threads or 1):
                    with socket.create_connection((host, port), timeout=10):
                        pass

            import concurrent.futures

            def connecting() -> float:
                start = time.perf_counter()
                burst()
                return (time.perf_counter() - start) * 1000 / (args.repeat // args.threads or 1)

            with concurrent.futures.ThreadPoolExecutor(args.threads) as pool:
                results[f"connect x{args.threads}"] = list(pool.map(lambda _: connecting(), range(args.threads)))
    finally:
        if server is not None:
            server.terminate()
            server.wait()

    print(f"{url}, {args.repeat} repetitions, Nagle's algorithm {'off' if args.no_delay else 'on'} on the probe's sockets (ms)")
    print(f"{'step':<12}{'median':>10}{'largest':>10}")
    for name in ("connect", f"connect x{args.threads}", "get 404", "put", "keep-alive", "pipelined", "close"):
        if name not in results:
            continue
        values = results[name]
        print(f"{name:<12}{statistics.median(values):>10.2f}{max(values):>10.2f}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
