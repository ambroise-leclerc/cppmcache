#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Ambroise Leclerc
"""What setup/download.sh tries again, and what it gives up at once, against a server that fails as told.

Run as: Download.py <download.sh>
"""

import http.server
import os
import subprocess
import sys
import tempfile
import threading

CONTENT = b"the archive"


class Handler(http.server.BaseHTTPRequestHandler):
    """Answers each request with the next step of the plan, and the last one from then on."""

    plan: list = []
    seen: list = []

    def do_GET(self):
        step = self.plan[min(len(self.seen), len(self.plan) - 1)]
        self.seen.append(self.headers.get("Authorization"))
        if step == "reset":
            self.connection.close()
            return
        if step == "cut":
            self.send_response(200)
            self.send_header("Content-Length", str(len(CONTENT)))
            self.end_headers()
            self.wfile.write(CONTENT[:4])
            return
        self.send_response(step)
        body = CONTENT if step == 200 else b"an error page"
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, *arguments):
        pass


class Server(http.server.ThreadingHTTPServer):
    def handle_error(self, request, client_address):
        pass  # the connections this test resets


def main():
    script = sys.argv[1]
    server = Server(("127.0.0.1", 0), Handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    url = f"http://127.0.0.1:{server.server_address[1]}/archive.tar.gz"
    environment = {**os.environ, "CPPMCACHE_SETUP_ATTEMPTS": "3", "CPPMCACHE_SETUP_RETRY_SECONDS": "0", "no_proxy": "127.0.0.1"}

    # (what the server does, the status of the script, how many requests it makes)
    cases = [
        ([200], 0, 1),
        ([504, 200], 0, 2),
        ([429, 503, 200], 0, 3),
        (["reset", 200], 0, 2),
        (["cut", 200], 0, 2),
        ([504], 75, 3),
        (["reset"], 75, 3),
        ([404], 1, 1),
        ([403], 1, 1),
    ]
    with tempfile.TemporaryDirectory() as work:
        file = os.path.join(work, "archive.tar.gz")
        for plan, expected, requests in cases:
            Handler.plan, Handler.seen = plan, []
            if os.path.exists(file):
                os.remove(file)
            result = subprocess.run(
                ["bash", script, url, file, "-H", "Authorization: Bearer token"], env=environment, capture_output=True, text=True, check=False
            )
            problem = None
            if result.returncode != expected:
                problem = f"status {result.returncode}, {expected} expected"
            elif len(Handler.seen) != requests:
                problem = f"{len(Handler.seen)} requests, {requests} expected"
            elif set(Handler.seen) != {"Bearer token"}:
                problem = f"the options of curl were not passed on: {Handler.seen}"
            elif os.path.exists(file) != (expected == 0):
                problem = "the file is there after a failure, or is not after a success"
            elif expected == 0 and open(file, "rb").read() != CONTENT:
                problem = "the file is not what the server sent"
            if problem:
                sys.exit(f"{plan}: {problem}\n{result.stdout}{result.stderr}")

        # A server that does not answer at all.
        server.shutdown()
        server.server_close()
        result = subprocess.run(["bash", script, url, file], env=environment, capture_output=True, text=True, check=False)
        if result.returncode != 75:
            sys.exit(f"no server: status {result.returncode}, 75 expected\n{result.stderr}")
        # An error of curl that would come back: a protocol it does not know, as a certificate refused.
        result = subprocess.run(["bash", script, "nothing://x", file], env=environment, capture_output=True, text=True, check=False)
        if result.returncode != 1 or "Attempt" in result.stderr:
            sys.exit(f"unknown protocol: status {result.returncode}, 1 expected at once\n{result.stderr}")
    print("download.sh tries again what may be transient, and nothing else")


if __name__ == "__main__":
    main()
