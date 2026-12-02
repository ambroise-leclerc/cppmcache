#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Ambroise Leclerc
"""Checks that a cppmcache binary authenticates a public https:// server with the system's roots.

A released binary links its TLS library statically (OpenSSL) or uses the system's (Schannel), and
must find the roots of the machine it runs on, not those of the machine that built it. This
compiles one file through the binary with a read-only remote cache on a public HTTPS server, which
answers 404 to every key: one remote miss and no remote error mean that the TLS handshake and the
Web PKI verification succeeded.

    tools/check_tls.py --binary <cppmcache> --compiler <c++ or cl> --family gcc|clang|msvc

It needs access to the Internet. CPPMCACHE_CHECK_TLS_URL overrides the server.
"""

from __future__ import annotations

import argparse
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

DEFAULT_URL = "https://github.com/ambroise-leclerc/cppmcache-tls-probe"


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--compiler", required=True)
    parser.add_argument("--family", required=True, choices=["gcc", "clang", "msvc"])
    args = parser.parse_args()
    binary = args.binary.resolve()

    with tempfile.TemporaryDirectory() as work:
        directory = Path(work)
        (directory / "probe.cpp").write_text("int probe() { return 17; }\n")
        # Nothing inherited may reach the public server, credentials above all, and roots given to
        # OpenSSL by the environment would hide a binary that cannot find the system's.
        environment = {name: value for name, value in os.environ.items() if not name.startswith(("CPPMCACHE_", "SSL_CERT_"))}
        environment.update(
            CPPMCACHE_DIR=str(directory / "cache"),
            CPPMCACHE_LOG=str(directory / "cppmcache.log"),
            CPPMCACHE_REMOTE=os.environ.get("CPPMCACHE_CHECK_TLS_URL", DEFAULT_URL),
            CPPMCACHE_REMOTE_READ_ONLY="1",
        )
        if args.family == "msvc":
            command = [str(binary), args.compiler, "/nologo", "/c", "probe.cpp", "/Foprobe.obj"]
        else:
            command = [str(binary), args.compiler, "-c", "probe.cpp", "-o", "probe.o"]
        subprocess.run(command, cwd=directory, env=environment, check=True)
        stats = subprocess.run([str(binary), "--print-stats"], env=environment, capture_output=True, text=True, check=True).stdout

        def counter(name: str) -> int:
            match = re.search(rf"^{name}\t(\d+)$", stats, re.MULTILINE)
            return int(match.group(1)) if match else -1

        log_file = directory / "cppmcache.log"
        log = log_file.read_text() if log_file.exists() else ""
        if counter("remote_error") != 0 or counter("remote_miss") != 1:
            print(stats, log, sep="\n", file=sys.stderr)
            print(f"{environment['CPPMCACHE_REMOTE']} could not be reached over TLS with the system's roots", file=sys.stderr)
            return 1
    print(f"{binary}: TLS with the system's roots works")
    return 0


if __name__ == "__main__":
    sys.exit(main())
