#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Ambroise Leclerc
"""A minimal server of Bazel's HTTP caching protocol, for the tests of the remote cache.

It stores blobs in memory under /ac/<sha256> and /cas/<sha256> and answers GET, HEAD and PUT.
Like bazel-remote, it refuses a CAS blob whose content does not match its name.

    CacheServer.py -- <command> [arguments...]

starts the server on a free local port, runs the command with CPPMCACHE_TEST_REMOTE set to the
server's URL, and exits with the command's status. With --tls the server speaks HTTPS with the
certificate of tests/integration/tls and CPPMCACHE_TEST_CA names its root; with --token or --basic
it refuses requests without those credentials (401), which it passes to the command in
CPPMCACHE_TEST_TOKEN, or CPPMCACHE_TEST_USER and CPPMCACHE_TEST_PASSWORD.

If CPPMCACHE_TEST_REMOTE is already set, no server is started and the command talks to that one
instead, with the CPPMCACHE_TEST_ variables already set: this is how CI runs the same test against
a real bazel-remote.

    CacheServer.py --serve [--port N]

only serves, until interrupted.
"""

from __future__ import annotations

import argparse
import base64
import hashlib
import os
import re
import socket
import ssl
import subprocess
import sys
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

KEY = re.compile(r"^/(ac|cas)/([0-9a-f]{64})$")


class CacheHandler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    blobs: dict[str, bytes] = {}
    lock = threading.Lock()
    chunked = False
    close = False  # close the connection after every response, as an HTTP/1.0 server would
    authorization: str | None = None  # the Authorization header every request must carry

    def log_message(self, format: str, *args: object) -> None:  # noqa: A002 - name imposed by the base class
        if os.environ.get("CPPMCACHE_TEST_SERVER_VERBOSE"):
            super().log_message(format, *args)

    def reply(self, status: int, body: bytes = b"", *, head: bool = False) -> None:
        self.send_response(status)
        if self.close:
            # The rest of a pipelined batch is left unread: the client must send it again.
            self.send_header("Connection", "close")
            self.close_connection = True
        if self.chunked and body and not head:
            # Exercises the client's chunked decoding: the body is sent in two chunks.
            self.send_header("Transfer-Encoding", "chunked")
            self.end_headers()
            middle = len(body) // 2
            for part in (body[:middle], body[middle:]):
                if part:
                    self.wfile.write(f"{len(part):x}\r\n".encode() + part + b"\r\n")
            self.wfile.write(b"0\r\n\r\n")
            return
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        if not head:
            self.wfile.write(body)

    def setup(self) -> None:
        super().setup()
        # Responses to pipelined requests are small writes in a row: without this, Nagle's algorithm
        # holds each one until the client acknowledges the previous one, 40 ms later.
        self.connection.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)

    def authorised(self) -> bool:
        if self.authorization is None or self.headers.get("Authorization") == self.authorization:
            return True
        self.send_response(401)
        self.send_header("WWW-Authenticate", 'Basic realm="cppmcache test"')
        self.send_header("Content-Length", "0")
        self.end_headers()
        return False

    def lookup(self, *, head: bool) -> None:
        if not self.authorised():
            return
        if not KEY.match(self.path):
            self.reply(400, head=head)
            return
        with self.lock:
            body = self.blobs.get(self.path)
        if body is None:
            self.reply(404, head=head)
        else:
            self.reply(200, body, head=head)

    def do_GET(self) -> None:  # noqa: N802 - name imposed by the base class
        self.lookup(head=False)

    def do_HEAD(self) -> None:  # noqa: N802
        self.lookup(head=True)

    def do_PUT(self) -> None:  # noqa: N802
        body = self.rfile.read(int(self.headers.get("Content-Length", "0")))
        if not self.authorised():
            return
        match = KEY.match(self.path)
        if not match:
            self.reply(400)
            return
        if match.group(1) == "cas" and hashlib.sha256(body).hexdigest() != match.group(2):
            self.reply(400)
            return
        with self.lock:
            self.blobs[self.path] = body
        self.reply(200)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--serve", action="store_true", help="only serve, until interrupted")
    parser.add_argument("--port", type=int, default=0, help="port to listen on (default: a free one)")
    parser.add_argument("--chunked", action="store_true", help="answer GET requests with chunked bodies")
    parser.add_argument("--close", action="store_true", help="close the connection after every response")
    parser.add_argument("--tls", action="store_true", help="speak HTTPS with the certificate of tests/integration/tls")
    credentials = parser.add_mutually_exclusive_group()
    credentials.add_argument("--token", help="require this bearer token")
    credentials.add_argument("--basic", metavar="USER:PASSWORD", help="require Basic authentication with these credentials")
    parser.add_argument("command", nargs=argparse.REMAINDER, help="command to run, after --")
    args = parser.parse_args()
    command = args.command[1:] if args.command[:1] == ["--"] else args.command

    if not args.serve and os.environ.get("CPPMCACHE_TEST_REMOTE"):
        return subprocess.run(command, check=False).returncode

    CacheHandler.chunked = args.chunked
    CacheHandler.close = args.close
    passed: dict[str, str] = {}
    if args.token:
        CacheHandler.authorization = f"Bearer {args.token}"
        passed["CPPMCACHE_TEST_TOKEN"] = args.token
    elif args.basic:
        user, _, password = args.basic.partition(":")
        CacheHandler.authorization = "Basic " + base64.b64encode(args.basic.encode()).decode()
        passed.update(CPPMCACHE_TEST_USER=user, CPPMCACHE_TEST_PASSWORD=password)
    # A parallel build opens dozens of connections at once: socketserver's backlog of 5 makes
    # Windows refuse the others and retry them hundreds of milliseconds later.
    ThreadingHTTPServer.request_queue_size = 128
    server = ThreadingHTTPServer(("127.0.0.1", args.port), CacheHandler)
    scheme = "http"
    if args.tls:
        certificates = os.path.join(os.path.dirname(os.path.abspath(__file__)), "tls")
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        context.load_cert_chain(os.path.join(certificates, "server.pem"), os.path.join(certificates, "server.key"))
        server.socket = context.wrap_socket(server.socket, server_side=True)
        passed["CPPMCACHE_TEST_CA"] = os.path.join(certificates, "ca.pem")
        scheme = "https"
    url = f"{scheme}://127.0.0.1:{server.server_address[1]}"
    if args.serve:
        print(url, flush=True)
        try:
            server.serve_forever()
        except KeyboardInterrupt:
            pass
        return 0
    if not command:
        parser.error("a command is required unless --serve is given")
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    try:
        environment = dict(os.environ, CPPMCACHE_TEST_REMOTE=url, **passed)
        return subprocess.run(command, env=environment, check=False).returncode
    finally:
        server.shutdown()


if __name__ == "__main__":
    sys.exit(main())
