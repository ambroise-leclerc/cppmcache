#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Ambroise Leclerc
"""A TCP proxy that adds the latency and the bandwidth limit of a network link.

Every byte that crosses the proxy, in either direction, arrives `--delay-ms` later than it was sent,
and each direction is one link of `--bandwidth-mbit`, shared by all connections: a chunk waits for
the link to be free, takes its transmission time on it, then travels for the delay. A round trip
through the proxy therefore costs twice the delay, as a real round trip would.

The TCP handshake is modelled too: the first bytes of a connection cannot arrive before the round
trip of the handshake plus their own delay. Otherwise it is a model, not a network: the TCP
connections on either side are local, so there is no packet loss, no congestion control and no slow
start. What it reproduces is what dominates a cache client on a distant server: round trips and
transfer times.

    tools/latency_proxy.py --target 127.0.0.1:9090 --delay-ms 10 --bandwidth-mbit 100

prints the address it listens on (127.0.0.1 and a free port unless --listen says otherwise), then
serves until interrupted.
"""

from __future__ import annotations

import argparse
import asyncio
import sys
import time


class Link:
    """One direction of the network: a delay and a bandwidth shared by every connection."""

    def __init__(self, delay: float, bytes_per_second: float | None) -> None:
        self.delay = delay
        self.bytes_per_second = bytes_per_second
        self.free_at = 0.0

    def arrival(self, size: int) -> float:
        """When a chunk of `size` bytes sent now arrives at the other end."""
        now = time.monotonic()
        start = max(now, self.free_at)
        finish = start + (size / self.bytes_per_second if self.bytes_per_second else 0.0)
        self.free_at = finish
        return finish + self.delay


async def pump(reader: asyncio.StreamReader, writer: asyncio.StreamWriter, link: Link, not_before: float = 0.0) -> None:
    """Copies one direction, each chunk released at its arrival time, in order, none before `not_before`."""
    queue: asyncio.Queue[tuple[float, bytes]] = asyncio.Queue()

    async def deliver() -> None:
        while True:
            arrival, data = await queue.get()
            if not data:
                break
            wait = arrival - time.monotonic()
            if wait > 0:
                await asyncio.sleep(wait)
            writer.write(data)
            await writer.drain()
        if writer.can_write_eof():
            try:
                writer.write_eof()
            except OSError:
                pass  # the other end has gone already

    delivery = asyncio.create_task(deliver())
    try:
        while data := await reader.read(65536):
            queue.put_nowait((max(link.arrival(len(data)), not_before), data))
    except ConnectionError:
        pass
    queue.put_nowait((0.0, b""))
    try:
        await delivery
    except ConnectionError:
        pass


async def serve(arguments: argparse.Namespace) -> None:
    rate = arguments.bandwidth_mbit * 1e6 / 8 if arguments.bandwidth_mbit else None
    upstream = Link(arguments.delay_ms / 1000, rate)
    downstream = Link(arguments.delay_ms / 1000, rate)
    target_host, _, target_port = arguments.target.rpartition(":")

    async def handle(client_reader: asyncio.StreamReader, client_writer: asyncio.StreamWriter) -> None:
        # The client may send at once, but on a real link its first bytes would leave after the
        # handshake's round trip.
        handshaken = time.monotonic() + 3 * upstream.delay
        try:
            server_reader, server_writer = await asyncio.open_connection(target_host, int(target_port))
        except OSError:
            client_writer.close()
            return
        await asyncio.gather(pump(client_reader, server_writer, upstream, handshaken), pump(server_reader, client_writer, downstream))
        for writer in (client_writer, server_writer):
            writer.close()

    host, _, port = arguments.listen.rpartition(":")
    server = await asyncio.start_server(handle, host, int(port))
    address = server.sockets[0].getsockname()
    print(f"{address[0]}:{address[1]}", flush=True)
    async with server:
        await server.serve_forever()


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--target", required=True, help="host:port to forward to")
    parser.add_argument("--listen", default="127.0.0.1:0", help="host:port to listen on (default: a free local port)")
    parser.add_argument("--delay-ms", type=float, default=0.0, help="one-way delay of each direction, in milliseconds")
    parser.add_argument("--bandwidth-mbit", type=float, default=0.0, help="bandwidth of each direction, in Mbit/s (0: unlimited)")
    arguments = parser.parse_args()
    if arguments.delay_ms < 0 or arguments.bandwidth_mbit < 0:
        parser.error("--delay-ms and --bandwidth-mbit cannot be negative")
    try:
        asyncio.run(serve(arguments))
    except KeyboardInterrupt:
        pass
    return 0


if __name__ == "__main__":
    sys.exit(main())
