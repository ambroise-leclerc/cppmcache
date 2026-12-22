#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Ambroise Leclerc
"""The version of a release candidate, from CMakeLists.txt to the setup action.

    ReleaseCandidate.py <root of the repository>

The script of the "Install cppmcache" step of action.yml runs as GitHub runs it, with a curl that answers
from a directory laid out as the releases of the repository are.
"""

import hashlib
import io
import os
import pathlib
import re
import subprocess
import sys
import tarfile
import tempfile
import textwrap

root = pathlib.Path(sys.argv[1]).resolve()
sys.dont_write_bytecode = True
sys.path.insert(0, str(root / "tools"))
from project_version import parse  # noqa: E402  (found through the path above)


def check(condition, message):
    if not condition:
        sys.exit(f"ReleaseCandidate.py: {message}")


def cmake(number, prerelease):
    return f'project(cppmcache VERSION {number}\n    LANGUAGES CXX)\nset(cppmcache_prerelease "{prerelease}")\n'


def refused(text):
    try:
        parse(text)
    except ValueError:
        return True
    return False


check(parse(cmake("1.0.0", "")) == "1.0.0", "the version of a release is misread")
check(parse(cmake("1.0.0", "rc.1")) == "1.0.0-rc.1", "the version of a release candidate is misread")
for number, prerelease in (("1.0", ""), ("1.0.0", "rc1"), ("1.0.0", "rc.0"), ("1.0.0", "beta.1")):
    check(refused(cmake(number, prerelease)), f"{number} with '{prerelease}' is accepted, and no tag would publish it")
check(refused("project(cppmcache VERSION 1.0.0\n"), "a CMakeLists.txt without cppmcache_prerelease is accepted")

step = re.search(r"^      id: install\n.*?^      run: \|\n(.*?)^    \S", (root / "action.yml").read_text(encoding="utf-8"), re.DOTALL | re.MULTILINE)
check(step, "the install step of action.yml is not found")
script = textwrap.dedent(re.sub(r"^    #.*\n", "", step.group(1), flags=re.MULTILINE))

# Answers a request for https://<path> with the file <releases>/<path>, or as curl -f does without one.
FAKE_CURL = """#!/usr/bin/env bash
while [ $# -gt 0 ]; do
  case "$1" in
    -o) file="$2"; shift ;;
    https://*) url="$1" ;;
  esac
  shift
done
if cp "${RELEASES}/${url#https://}" "$file" 2> /dev/null; then printf 200; else printf 404; exit 22; fi
"""


def publish(releases, version):
    name = f"cppmcache-{version}-linux-x86_64"
    program = f"#!/bin/sh\necho cppmcache version {version}\n".encode()
    directory = releases / "github.com/ambroise-leclerc/cppmcache/releases/download" / f"v{version}"
    directory.mkdir(parents=True)
    with tarfile.open(directory / f"{name}.tar.gz", "w:gz") as archive:
        member = tarfile.TarInfo(f"{name}/bin/cppmcache")
        member.size, member.mode = len(program), 0o755
        archive.addfile(member, io.BytesIO(program))
    digest = hashlib.sha256((directory / f"{name}.tar.gz").read_bytes()).hexdigest()
    (directory / "SHA256SUMS").write_text(f"{digest}  {name}.tar.gz\n")


with tempfile.TemporaryDirectory() as temporary:
    work = pathlib.Path(temporary)
    releases = work / "releases"
    publish(releases, "1.0.0-rc.1")
    publish(releases, "0.9.0")
    # What GitHub answers while 1.0.0-rc.1 is the newest: a pre-release is never the latest release.
    latest = releases / "api.github.com/repos/ambroise-leclerc/cppmcache/releases/latest"
    latest.parent.mkdir(parents=True)
    latest.write_text('{\n  "tag_name": "v0.9.0",\n  "prerelease": false\n}\n')
    (work / "bin").mkdir()
    (work / "bin" / "curl").write_text(FAKE_CURL)
    (work / "bin" / "curl").chmod(0o755)

    def install(asked, own):
        """The version the action installs when `asked` is given and it belongs to the release `own`."""
        runner = pathlib.Path(tempfile.mkdtemp(dir=work))
        environment = {name: value for name, value in os.environ.items() if not name.startswith(("CPPMCACHE_", "GITHUB_", "RUNNER_"))}
        environment.update(
            PATH=f"{work / 'bin'}{os.pathsep}{os.environ['PATH']}", RELEASES=str(releases),
            RUNNER_OS="Linux", RUNNER_ARCH="X64", RUNNER_TEMP=str(runner), GITHUB_ACTION_PATH=str(root),
            GITHUB_PATH=str(runner / "path"), GITHUB_ENV=str(runner / "env"), GITHUB_OUTPUT=str(runner / "output"),
            CPPMCACHE_SETUP_VERSION=asked, CPPMCACHE_SETUP_RELEASE=own, CPPMCACHE_SETUP_VERIFY="false",
            CPPMCACHE_SETUP_ON_FAILURE="fail", CPPMCACHE_SETUP_TOKEN="", CPPMCACHE_SETUP_SHA256SUMS="",
            CPPMCACHE_SETUP_BASE="", CPPMCACHE_SETUP_REMOTE="", CPPMCACHE_SETUP_MAX_SIZE="", CPPMCACHE_SETUP_ACTION_REF="")
        result = subprocess.run(["bash", "-c", script], env=environment, capture_output=True, text=True, check=False)
        check(result.returncode == 0, f"version '{asked}' of the action {own} is not installed:\n{result.stdout}{result.stderr}")
        output = dict(line.split("=", 1) for line in (runner / "output").read_text().splitlines())
        check(f"cppmcache version {output['version']}\n" in result.stdout, "the binary installed is not the one announced")
        return output["version"]

    check(install("", "1.0.0-rc.1") == "1.0.0-rc.1", "the action of a release candidate does not install it")
    for asked in ("1.0.0-rc.1", "v1.0.0-rc.1"):
        check(install(asked, "0.9.0") == "1.0.0-rc.1", "a release candidate asked for by its name is not installed")
    check(install("latest", "1.0.0-rc.1") == "0.9.0", "version: latest installs a release candidate")
print("ReleaseCandidate.py: passed")
