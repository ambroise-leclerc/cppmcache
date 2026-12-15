#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Ambroise Leclerc
"""Waits until a gRPC server answers on a port: WaitForGrpc.py PORT [SECONDS].

A container's published port accepts connections before the server inside it is ready, so a
connection alone proves nothing. This sends the HTTP/2 connection preface and waits for the
server's first frame, which only a server that is up sends.
"""

from __future__ import annotations

import socket
import sys
import time

PREFACE = b"PRI * HTTP/2.0\r\n\r\nSM\r\n\r\n" + b"\0\0\0\x04\0\0\0\0\0"  # then an empty SETTINGS frame


def answers(port: int) -> bool:
    try:
        with socket.create_connection(("127.0.0.1", port), timeout=2) as connection:
            connection.sendall(PREFACE)
            return bool(connection.recv(9))  # any byte of the first frame: TCP keeps no message boundaries
    except OSError:
        return False


def main() -> int:
    port = int(sys.argv[1])
    deadline = time.monotonic() + (int(sys.argv[2]) if len(sys.argv) > 2 else 60)
    while time.monotonic() < deadline:
        if answers(port):
            return 0
        time.sleep(1)
    print(f"no gRPC server answers on port {port}", file=sys.stderr)
    return 1


if __name__ == "__main__":
    sys.exit(main())
