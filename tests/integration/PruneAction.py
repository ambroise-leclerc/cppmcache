#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Ambroise Leclerc
"""Runs prune/prune.py against a server that answers as GitHub's cache API does.

    PruneAction.py <prune.py>
"""

import datetime
import http.server
import json
import os
import subprocess
import sys
import threading
import urllib.parse


def stamp(days_ago):
    moment = datetime.datetime.now(datetime.timezone.utc) - datetime.timedelta(days=days_ago)
    return moment.strftime("%Y-%m-%dT%H:%M:%S.1234567Z")


def cache(number, key, created, accessed=0, ref="refs/heads/main", version="v1"):
    return {"id": number, "key": key, "ref": ref, "version": version, "created_at": stamp(created),
            "last_accessed_at": stamp(accessed), "size_in_bytes": 1048576}


GCC = "cppmcache-Linux-X64-g++-0123456789ab--"
ADDITIONS = "cppmcache-additions-Linux-X64-g++-0123456789ab--"
OLD = "cppmcache-Linux-X64-clang++-ffffffffffff--"
CACHES = [
    cache(1, GCC + "100-1", 3),
    cache(2, GCC + "200-1", 1),
    cache(3, GCC + "200-2", 0),
    # Another ref, and another version of actions/cache: each keeps its own newest.
    cache(4, GCC + "150-1", 2, ref="refs/pull/1/merge"),
    cache(5, GCC + "120-1", 2, version="v2"),
    # The last cache of a compiler no longer used.
    cache(6, OLD + "90-1", 40, accessed=30),
    cache(7, OLD + "80-1", 41, accessed=31),
    # Not the setup action's.
    cache(8, "cppmcache-fuzz-corpus", 50, accessed=50),
    cache(9, "cppmcache-build-123-1", 50, accessed=50),
    cache(10, "cppmcache-build-124-1", 1),
    # What save-additions keeps supersedes only its own kind.
    cache(11, ADDITIONS + "210-1", 1, ref="refs/pull/1/merge"),
    cache(12, ADDITIONS + "220-1", 0, ref="refs/pull/1/merge"),
    # Enough others for a second page.
    *[cache(1000 + index, f"cppmcache-macOS-ARM64-any-compiler-j{index}-{index + 1}-1", 1) for index in range(100)],
]


class Handler(http.server.BaseHTTPRequestHandler):
    deleted = []
    failures = 1  # one listing fails, as a transient error would

    def answer(self, status, body=None):
        data = json.dumps(body).encode() if body is not None else b""
        self.send_response(status)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self):
        if self.headers["Authorization"] != "Bearer test-token":
            return self.answer(401, {})
        if Handler.failures:
            Handler.failures -= 1
            return self.answer(502, {})
        query = urllib.parse.parse_qs(urllib.parse.urlparse(self.path).query)
        page = int(query["page"][0])
        matching = [entry for entry in CACHES if entry["key"].startswith(query["key"][0])]
        self.answer(200, {"actions_caches": matching[(page - 1) * 100:page * 100]})

    def do_DELETE(self):
        Handler.deleted.append(int(self.path.rsplit("/", 1)[1]))
        self.answer(204)

    def log_message(self, *_):
        pass


def prune(script, url, **settings):
    Handler.deleted = []
    # On top of this environment: Windows opens no socket without SystemRoot.
    environment = {**os.environ, "CPPMCACHE_PRUNE_UNUSED_DAYS": "", "CPPMCACHE_PRUNE_DRY_RUN": "false", "GITHUB_API_URL": url, "GITHUB_REPOSITORY": "owner/name", "GITHUB_TOKEN": "test-token", **settings}
    result = subprocess.run([sys.executable, "-I", script], env=environment, capture_output=True, text=True)
    return result.returncode, result.stdout + result.stderr, sorted(Handler.deleted)


def expect(what, got, wanted, output):
    if got != wanted:
        sys.exit(f"{what}: deleted {got}, {wanted} expected\n{output}")


def main():
    script = sys.argv[1]
    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    url = f"http://127.0.0.1:{server.server_port}"
    status, output, deleted = prune(script, url)
    expect("superseded entries", (status, deleted), (0, [1, 2, 7, 11]), output)
    status, output, deleted = prune(script, url, CPPMCACHE_PRUNE_UNUSED_DAYS="14")
    expect("with unused-days", (status, deleted), (0, [1, 2, 6, 7, 11]), output)
    status, output, deleted = prune(script, url, CPPMCACHE_PRUNE_DRY_RUN="true")
    expect("dry run", (status, deleted), (0, []), output)
    if "4 of 112 caches to delete" not in output:
        sys.exit(f"the dry run does not say what it would delete:\n{output}")
    status, output, deleted = prune(script, url, GITHUB_TOKEN="wrong")
    expect("refused", (status, deleted), (1, []), output)
    status, output, deleted = prune(script, url, CPPMCACHE_PRUNE_UNUSED_DAYS="soon")
    expect("unreadable unused-days", (status, deleted), (1, []), output)
    print("prune action test passed")


if __name__ == "__main__":
    main()
