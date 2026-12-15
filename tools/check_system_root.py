#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Ambroise Leclerc
"""Tells whether cppmcache trusts a root that an administrator installed in the system's store.

    tools/check_system_root.py --binary <cppmcache> --compiler <c++ or cl> --family gcc|clang|msvc
                               [--expect trusted|untrusted]

It serves https with the certificate of tests/integration/tls, whose root is that of ca.pem, and
compiles one file through the binary with that server as the remote cache and no
CPPMCACHE_REMOTE_CA_CERT. If the root was installed in the system's store beforehand (CI does it
with `security add-trusted-cert` on macOS and certutil on Windows), the handshake succeeds
and the compilation stores its result remotely; if not, it is a remote error. The answer is printed;
--expect makes a different one a failure.
"""

from __future__ import annotations

import argparse
import os
import re
import ssl
import subprocess
import sys
import tempfile
import urllib.error
import urllib.request
from pathlib import Path

HERE = Path(__file__).resolve().parent
SERVER = HERE.parent / "tests" / "integration" / "CacheServer.py"


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--compiler", required=True)
    parser.add_argument("--family", required=True, choices=["gcc", "clang", "msvc"])
    parser.add_argument("--expect", choices=["trusted", "untrusted"])
    args = parser.parse_args()
    binary = args.binary.resolve()

    server = subprocess.Popen([sys.executable, str(SERVER), "--serve", "--tls"], stdout=subprocess.PIPE, text=True)
    try:
        assert server.stdout is not None
        url = server.stdout.readline().strip()
        if not url.startswith("https://"):
            print("the test server did not start", file=sys.stderr)
            return 1
        # The negative answer only means something if the server works: reach it with its own root.
        try:
            urllib.request.urlopen(f"{url}/ac/{'0' * 64}", timeout=10, context=ssl.create_default_context(cafile=str(SERVER.parent / "tls" / "ca.pem")))
        except urllib.error.HTTPError:
            pass  # 404: the server answers
        except OSError as error:
            print(f"the test server cannot be reached even with its own root: {error}", file=sys.stderr)
            return 1
        with tempfile.TemporaryDirectory() as work:
            directory = Path(work)
            (directory / "probe.cpp").write_text("int probe() { return 17; }\n")
            environment = {name: value for name, value in os.environ.items() if not name.startswith(("CPPMCACHE_", "SSL_CERT_"))}
            environment.update(CPPMCACHE_DIR=str(directory / "cache"), CPPMCACHE_LOG=str(directory / "cppmcache.log"), CPPMCACHE_REMOTE=url)
            if args.family == "msvc":
                command = [str(binary), args.compiler, "/nologo", "/c", "probe.cpp", "/Foprobe.obj"]
            else:
                command = [str(binary), args.compiler, "-c", "probe.cpp", "-o", "probe.o"]
            subprocess.run(command, cwd=directory, env=environment, check=True)
            stats = subprocess.run([str(binary), "--print-stats"], env=environment, capture_output=True, text=True, check=True).stdout

            def counter(name: str) -> int:
                match = re.search(rf"^{name}\t(\d+)$", stats, re.MULTILINE)
                return int(match.group(1)) if match else -1

            errors, misses = counter("remote_error"), counter("remote_miss")
            log_file = directory / "cppmcache.log"
            log = log_file.read_text() if log_file.exists() else ""
            print(log, end="")
    finally:
        server.terminate()
        server.wait()
    if errors < 0:
        print(stats, file=sys.stderr)
        print("the statistics have no remote_error counter", file=sys.stderr)
        return 1
    if errors == 0 and misses < 1:
        # Nothing went wrong, but nothing reached the server either: no evidence of a handshake.
        print(stats, file=sys.stderr)
        print("the compilation made no request to the server", file=sys.stderr)
        return 1
    if errors > 0 and not re.search(r"unknown_ca|certificate|untrusted", log, re.IGNORECASE):
        # Some other failure: it says nothing about the roots.
        print("the remote error is not a certificate rejection", file=sys.stderr)
        return 1
    answer = "trusted" if errors == 0 else "untrusted"
    print(f"{url}: its root is {answer} by {binary.name}")
    if args.expect and args.expect != answer:
        print(f"expected the root to be {args.expect}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
