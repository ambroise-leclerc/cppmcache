#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Ambroise Leclerc
"""Runs the remote cache tests against a bazel-remote binary, on any platform.

    RealServer.py --binary <bazel-remote> --build-dir <build directory>

The same four runs as the Linux job of CI makes with the container image: over http and grpc
without credentials, then (with a cppmcache built with TLS) over https and grpcs with the
certificate of tests/integration/tls and Basic authentication. The binary runs from where it was
put by the job: CI downloads it, or builds it with Go on Windows, where the project publishes none.
"""

from __future__ import annotations

import argparse
import base64
import hashlib
import os
import socket
import subprocess
import sys
import tempfile
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
USER, PASSWORD = "tester", "bazel-remote-password-7f3a"


def listening(port: int) -> bool:
    try:
        with socket.create_connection(("127.0.0.1", port), timeout=1):
            return True
    except OSError:
        return False


def wait_for(port: int, process: subprocess.Popen, seconds: int = 60) -> None:
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        if process.poll() is not None:
            raise SystemExit(f"bazel-remote exited with status {process.returncode} before it listened on port {port}")
        if listening(port):
            return
        time.sleep(0.5)
    raise SystemExit(f"nothing listens on port {port}")


class Server:
    def __init__(self, binary: Path, directory: Path, http: int, grpc: int, tls: bool) -> None:
        command = [str(binary), "--max_size=1", f"--dir={directory}", f"--http_address=127.0.0.1:{http}", f"--grpc_address=127.0.0.1:{grpc}"]
        if tls:
            # go-http-auth reads {SHA} entries: base64 of the SHA-1 of the password.
            htpasswd = directory.parent / "htpasswd"
            htpasswd.write_text(f"{USER}:{{SHA}}{base64.b64encode(hashlib.sha1(PASSWORD.encode()).digest()).decode()}\n")
            command += [f"--tls_cert_file={HERE / 'tls' / 'server.pem'}", f"--tls_key_file={HERE / 'tls' / 'server.key'}", f"--htpasswd_file={htpasswd}"]
        # A listener that is already there would answer in place of the server: refuse to go on.
        for port in (http, grpc):
            if listening(port):
                raise SystemExit(f"port {port} is already in use")
        self.process = subprocess.Popen(command)
        self.ports = (http, grpc)

    def __enter__(self) -> Server:
        try:
            for port in self.ports:
                wait_for(port, self.process)
        except BaseException:
            self.__exit__()
            raise
        return self

    def __exit__(self, *_: object) -> None:  # also called when the server did not start
        self.process.terminate()
        try:
            self.process.wait(10)
        except subprocess.TimeoutExpired:
            self.process.kill()


def run_ctest(build: Path, pattern: str, **environment: str) -> None:
    print(f"== ctest -R {pattern} with {environment}", flush=True)
    subprocess.run(["ctest", "--test-dir", str(build), "-R", pattern, "--no-tests=error", "--output-on-failure"], env=dict(os.environ, **environment), check=True)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--build-dir", type=Path, required=True)
    parser.add_argument("--no-tls", action="store_true", help="skip the runs over https and grpcs (a cppmcache built without TLS)")
    args = parser.parse_args()
    binary = args.binary.resolve()

    with tempfile.TemporaryDirectory() as work:
        root = Path(work)
        (root / "plain").mkdir()
        with Server(binary, root / "plain", 19090, 19092, tls=False):
            run_ctest(args.build_dir, r"integration\.remote\.plain", CPPMCACHE_TEST_REMOTE="http://127.0.0.1:19090")
            run_ctest(args.build_dir, r"integration\.remote\.plain", CPPMCACHE_TEST_REMOTE="http://127.0.0.1:19090", CPPMCACHE_REMOTE_COMPRESSION="zstd")
            run_ctest(args.build_dir, r"integration\.remote\.plain", CPPMCACHE_TEST_REMOTE="grpc://127.0.0.1:19092")
        if not args.no_tls:
            (root / "secure" / "data").mkdir(parents=True)
            credentials = {"CPPMCACHE_TEST_CA": str(HERE / "tls" / "ca.pem"), "CPPMCACHE_TEST_USER": USER, "CPPMCACHE_TEST_PASSWORD": PASSWORD}
            with Server(binary, root / "secure" / "data", 19091, 19093, tls=True):
                run_ctest(args.build_dir, r"integration\.remote\.https-basic", CPPMCACHE_TEST_REMOTE="https://127.0.0.1:19091", **credentials)
                run_ctest(args.build_dir, r"integration\.remote\.https-basic", CPPMCACHE_TEST_REMOTE="grpcs://127.0.0.1:19093", **credentials)
    return 0


if __name__ == "__main__":
    sys.exit(main())
