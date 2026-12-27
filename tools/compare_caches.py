#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Ambroise Leclerc
"""Compares the build times of a CMake project without a cache, with ccache, sccache and cppmcache.

The project is copied twice into the work folder, as two checkouts, then built in rounds. In each
round every launcher runs the same scenarios, one launcher after the other, so that a slow spell
of the machine falls on all of them rather than on one:

  1. cold: full build, empty cache;
  2. warm: full build from an empty build folder, populated cache;
  3. edit: incremental build after a comment is appended to a file (--edit);
  4. revert: incremental build after reverting to the original file;
  5. insert: incremental build after a comment line is inserted above the first line of that file,
     which moves every other one;
  6. relocated: full build of the second checkout, populated cache;
  7. remote-cold (cppmcache only): full build, empty local cache, empty remote cache;
  8. remote-warm (cppmcache only): full build, empty local cache, remote cache populated by 7.

sccache is measured when --sccache names it. It runs a server, which is started before each round
on a port of its own and stopped after it.

The checkouts are <work>/trees/a and <work>/trees/b. CCACHE_BASEDIR and CPPMCACHE_BASEDIR are
set to <work>/trees, and SCCACHE_BASEDIRS to the two checkouts, so that the two checkouts can share entries; the dependencies fetched by CPM
are kept outside it, in <work>/cpm, as they would be in a user's home directory.

The remote scenarios use the test server of Bazel's HTTP caching protocol in
tests/integration/CacheServer.py, or a bazel-remote started with Docker (--remote-server), fresh
in every round so that remote-cold starts empty. --remote-tls makes the server speak https with
the test certificate of tests/integration/tls. --remote-delay-ms and --remote-bandwidth-mbit put
tools/latency_proxy.py between cppmcache and the server, to model a distant one.

To measure a real link, --remote-url names a server that is already running, on another host: a
bazel-remote or any server of the Remote Execution API (http://, https://, grpc:// or grpcs://).
--remote-ca-cert names the root of its certificate, if the system's do not trust it, and the
credentials are read from the CPPMCACHE_REMOTE_USER, _PASSWORD and _TOKEN variables (or their
_FILE forms) of the environment. The remote-cold scenario needs an empty remote cache: since the
script cannot empty a server it did not start, --remote-reset-command gives a shell command that
does, run before each round, and is required (unless remote-cold is skipped): it must stop the
server, delete the cache directory and start it again. The report
gives the round trip to the server, measured as the median time of 20 TCP connections.

To measure what one machine gets from another, run the script on both, with the same --work and the
same compiler: with --remote-role fill on the first, which measures remote-cold only and leaves the
server populated, then with --remote-role read on the second, which measures remote-warm only and
stores nothing. Each identifies its compiler by content, as machines must to share anything. A miss
on the second is a result, and the report gives its reason.

Each cell of the report is the median of the rounds, with the lowest and highest times. The
report is written in English, because it is published in the CI job summary.

Example:
    tools/compare_caches.py --source . --work /tmp/bench --cppmcache build-gcc/cppmcache \\
        --edit src/cppmcache/Hash.cppm --runs 5 --cmake-arg=-DCMAKE_CXX_COMPILER=g++
"""

from __future__ import annotations

import argparse
import json
import os
import shutil
import socket
import ssl
import statistics
import subprocess
import sys
import time
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path

# ccache counters that denote a compilation passed to the compiler without going through the cache.
CCACHE_UNCACHEABLE = (
    "autoconf_test", "bad_compiler_arguments", "bad_input_file", "bad_output_file", "called_for_preprocessing",
    "compiler_check_failed", "compiler_produced_empty_output", "compiler_produced_no_output",
    "compiler_produced_stdout", "could_not_find_compiler", "could_not_use_modules",
    "could_not_use_precompiled_header", "disabled", "error_hashing_extra_file", "internal_error",
    "modified_input_file", "multiple_source_files", "no_input_file", "output_to_stdout", "preprocessor_error",
    "unsupported_code_directive", "unsupported_compiler_option", "unsupported_environment_variable",
    "unsupported_source_encoding", "unsupported_source_language",
)

SCENARIOS = [
    ("cold", "Clean build, empty cache"),
    ("warm", "Clean build, populated cache"),
    ("edit", "Incremental build after a trailing comment in `{edit}`"),
    ("revert", "Incremental build after reverting that edit"),
    ("insert", "Incremental build after a comment line inserted above the code of `{edit}`"),
    ("relocated", "Clean build of a second checkout, populated cache"),
    ("remote-cold", "Clean build, empty local and remote caches"),
    ("remote-warm", "Clean build, empty local cache, populated remote cache"),
]

# Scenarios that only make sense for some launchers. Without a cache, a second checkout is just
# another clean build; ccache is not measured against the test server, which speaks only Bazel's
# protocol.
APPLIES = {
    "relocated": ("ccache", "sccache", "cppmcache"),
    "remote-cold": ("cppmcache",),
    "remote-warm": ("cppmcache",),
}

# Extensions of the binary module interfaces written by GCC, Clang and MSVC.
BMI_EXTENSIONS = (".gcm", ".pcm", ".ifc")

ROOT = Path(__file__).resolve().parent.parent
CACHE_SERVER = ROOT / "tests" / "integration" / "CacheServer.py"
LATENCY_PROXY = ROOT / "tools" / "latency_proxy.py"
TEST_CERTIFICATES = ROOT / "tests" / "integration" / "tls"
# The image CI tests against, pinned by digest.
BAZEL_REMOTE_IMAGE = "buchgr/bazel-remote-cache@sha256:c6e9c3ef67c20bfa558559f314cf4213ec8f890488e5722d42ee26cc743f576f"


class BuildFailed(Exception):
    """A configure or build step returned a non-zero status."""

    def __init__(self, command: list[str], tail: list[str]) -> None:
        super().__init__(" ".join(command))
        self.tail = tail


def run(command: list[str], *, env: dict[str, str], cwd: Path | None = None, log: Path) -> None:
    """Runs a command; on failure, prints the end of its output and raises BuildFailed."""
    with log.open("ab") as output:
        output.write(f"\n$ {' '.join(command)}\n".encode())
        output.flush()
        status = subprocess.run(command, env=env, cwd=cwd, stdout=output, stderr=subprocess.STDOUT, check=False)
    if status.returncode != 0:
        tail = log.read_text(errors="replace").splitlines()[-40:]
        print(f"command failed ({status.returncode}): {' '.join(command)}\n" + "\n".join(tail), file=sys.stderr)
        raise BuildFailed(command, tail)


def print_stats(tool: str, env: dict[str, str]) -> dict[str, int]:
    """Reads the "name<TAB>value" counters of ccache or cppmcache."""
    output = subprocess.run([tool, "--print-stats"], env=env, capture_output=True, text=True, check=True).stdout
    stats: dict[str, int] = {}
    for line in output.splitlines():
        name, _, value = line.rpartition("\t")
        if value.strip().lstrip("-").isdigit():
            stats[name] = int(value)
    return stats


def sccache_stats(report: dict) -> dict[str, int]:
    """Hits, misses and uncached compilations of what `sccache --show-stats --stats-format=json` prints."""
    stats = report["stats"]

    def total(counter: str) -> int:
        return sum(stats[counter]["counts"].values())

    return {
        "hits": total("cache_hits"),
        "misses": total("cache_misses"),
        # Neither the calls that compile nothing, such as a link, nor those that ask for no object.
        "uncached": stats["non_cacheable_compilations"] + stats["requests_not_cacheable"],
    }


def free_port() -> int:
    with socket.socket() as listener:
        listener.bind(("127.0.0.1", 0))
        return listener.getsockname()[1]


def tool_version(tool: str) -> str:
    """Version number from the first line of `<tool> --version`, such as "4.12.3"."""
    output = subprocess.run([tool, "--version"], capture_output=True, text=True, check=False).stdout
    words = output.splitlines()[0].split() if output else []
    return words[-1] if words else "unknown"


def read_profile(log: Path) -> dict | None:
    """Sums the phases that cppmcache wrote to CPPMCACHE_LOG, in seconds, over all its calls.

    "own" is the time of cppmcache itself: the total of each call minus its compile phase."""
    if not log.is_file():
        return None
    phases: dict[str, float] = {}
    calls = 0
    for line in log.read_text(encoding="utf-8", errors="replace").splitlines():
        fields = line.split("\t")
        # Since 0.4 a line starts with the time of the call, in UTC: "2026-11-30T23:10:35.827Z".
        if fields and fields[0].endswith("Z") and "T" in fields[0]:
            fields = fields[1:]
        # "error" and "remote error" lines are diagnostics written before the outcome of the same
        # call, whose line carries the times of the whole call.
        if len(fields) < 4 or not fields[3].startswith("total=") or fields[0] in ("error", "remote error"):
            continue
        calls += 1
        call: dict[str, float] = {}
        for item in fields[3].split():
            name, _, value = item.partition("=")
            try:
                call[name] = call.get(name, 0.0) + float(value) / 1000
            except ValueError:
                continue
        call["own"] = call.get("total", 0.0) - call.get("compile", 0.0)
        for name, seconds in call.items():
            phases[name] = phases.get(name, 0.0) + seconds
    return {"calls": calls, "phases": {name: round(seconds, 3) for name, seconds in sorted(phases.items())}}


def count_bmis(build: Path) -> int:
    """Number of binary module interfaces in a build folder."""
    return sum(1 for path in build.rglob("*") if path.suffix in BMI_EXTENSIONS and path.is_file())


MEASURED_LINK: dict[str, float] = {}  # the round trip to the external server, once it has been prepared

CREDENTIALS = ("CPPMCACHE_REMOTE_TOKEN", "CPPMCACHE_REMOTE_TOKEN_FILE", "CPPMCACHE_REMOTE_USER", "CPPMCACHE_REMOTE_PASSWORD",
               "CPPMCACHE_REMOTE_PASSWORD_FILE")


def round_trip_ms(url: str, samples: int = 20) -> float:
    """The median time of a TCP connection to the server of a URL, which costs one round trip."""
    parts = urllib.parse.urlsplit(url)
    default = {"http": 80, "https": 443, "grpc": 80, "grpcs": 443}[parts.scheme]
    # The name is resolved once, outside the timed connections: DNS is not part of the round trip.
    # The first address that connects is the one that is timed.
    chosen = None
    for family, kind, protocol, _, address in socket.getaddrinfo(parts.hostname, parts.port or default, type=socket.SOCK_STREAM):
        try:
            with socket.socket(family, kind, protocol) as connection:
                connection.settimeout(10)
                connection.connect(address)
            chosen = (family, kind, protocol, address)
            break
        except OSError:
            continue
    if chosen is None:
        sys.exit(f"cannot connect to {parts.hostname}")
    times = []
    for _ in range(samples):
        start = time.perf_counter()
        with socket.socket(chosen[0], chosen[1], chosen[2]) as connection:
            connection.settimeout(10)
            connection.connect(chosen[3])
            times.append((time.perf_counter() - start) * 1000)
    return statistics.median(times)


class CacheServer:
    """The server of the remote scenarios, and the proxy in front of it when one is asked for."""

    def __init__(self, args: argparse.Namespace) -> None:
        self.processes: list[subprocess.Popen] = []
        self.container: str | None = None
        self.env: dict[str, str] = {}
        scheme = "https" if args.remote_tls else "http"
        try:
            if args.remote_url:
                self.use_external_server(args)
                return
            if args.remote_server == "bazel-remote":
                address = self.start_bazel_remote(args.remote_tls)
            else:
                command = [sys.executable, str(CACHE_SERVER), "--serve"] + (["--tls"] if args.remote_tls else [])
                url = self.start(command)
                if not url.startswith(f"{scheme}://"):
                    raise RuntimeError("the test cache server did not start")
                address = url.split("://", 1)[1]
            if args.remote_delay_ms or args.remote_bandwidth_mbit:
                address = self.start([sys.executable, str(LATENCY_PROXY), "--target", address,
                                      "--delay-ms", str(args.remote_delay_ms), "--bandwidth-mbit", str(args.remote_bandwidth_mbit)])
            if args.remote_tls:
                self.env["CPPMCACHE_REMOTE_CA_CERT"] = str(TEST_CERTIFICATES / "ca.pem")
            if args.remote_compression:
                self.env["CPPMCACHE_REMOTE_COMPRESSION"] = "zstd"
            self.env["CPPMCACHE_REMOTE"] = f"{scheme}://{address}"
            self.wait_ready(self.env["CPPMCACHE_REMOTE"])
        except BaseException:
            self.stop()
            raise

    def use_external_server(self, args: argparse.Namespace) -> None:
        """A server that someone else runs: its URL and credentials, and emptied if a command says how."""
        if args.remote_reset_command:
            subprocess.run(args.remote_reset_command, shell=True, check=True)
        self.env["CPPMCACHE_REMOTE"] = args.remote_url
        if args.remote_ca_cert:
            self.env["CPPMCACHE_REMOTE_CA_CERT"] = str(args.remote_ca_cert.resolve())
        if args.remote_compression:
            self.env["CPPMCACHE_REMOTE_COMPRESSION"] = "zstd"
        for name in CREDENTIALS:
            if name in os.environ:
                self.env[name] = os.environ[name]
        if args.remote_url.startswith(("http://", "https://")):
            self.wait_ready(args.remote_url, args.remote_ca_cert, external=True)
        else:
            self.wait_ready_grpc(args.remote_url, args.remote_ca_cert)
        # After the reset command, which may be what starts the server.
        MEASURED_LINK["round_trip_ms"] = round_trip_ms(args.remote_url)

    def start(self, command: list[str]) -> str:
        """Starts a process that prints its address first, and returns that line."""
        # A build keeps every core busy with compilers. A Windows thread that becomes ready waits for
        # its turn in units of the scheduler's quantum (about 15 ms), and the server needs a turn for
        # each request it answers: above normal, it gets one at once. (A request costs 0.2 ms in
        # the probe of tools/probe_remote_latency.py on an idle machine, and cppmcache's remote phase
        # 2 to 3 ms in the integration test, against about 220 ms per compilation in this benchmark.)
        priority = {"creationflags": subprocess.ABOVE_NORMAL_PRIORITY_CLASS} if sys.platform == "win32" else {}
        process = subprocess.Popen(command, stdout=subprocess.PIPE, text=True, **priority)
        self.processes.append(process)
        assert process.stdout is not None
        return process.stdout.readline().strip()

    def start_bazel_remote(self, tls: bool) -> str:
        command = ["docker", "run", "-d", "--rm", "-p", "127.0.0.1::8080"]
        options = ["--max_size=20", "--dir=/data"]
        if tls:
            command += ["-v", f"{TEST_CERTIFICATES}:/tls:ro"]
            options += ["--tls_cert_file=/tls/server.pem", "--tls_key_file=/tls/server.key"]
        self.container = subprocess.run(command + [BAZEL_REMOTE_IMAGE] + options, capture_output=True, text=True, check=True).stdout.strip()
        port = subprocess.run(["docker", "port", self.container, "8080/tcp"], capture_output=True, text=True, check=True).stdout
        return "127.0.0.1:" + port.split()[0].rpartition(":")[2]

    def wait_ready(self, url: str, authorities: Path | None = None, external: bool = False) -> None:
        """Waits for an http(s) server to answer. An https one is checked against the test root, or, if it is an
        external server, against `authorities` or the system's roots."""
        if not url.startswith("https"):
            context = None
        elif external:
            context = ssl.create_default_context(cafile=str(authorities) if authorities else None)  # the system's roots by default
        else:
            context = ssl.create_default_context(cafile=str(TEST_CERTIFICATES / "ca.pem"))
        for _ in range(60):
            try:
                urllib.request.urlopen(f"{url}/ac/{'0' * 64}", timeout=2, context=context)
                return
            except urllib.error.HTTPError as error:
                if error.code >= 500:
                    time.sleep(0.5)  # a proxy that is up while the cache behind it is not
                    continue
                return  # 404, or a request for credentials: the server answers
            except OSError:
                time.sleep(0.5)
        raise RuntimeError(f"the cache server at {url} did not answer")

    @staticmethod
    def wait_ready_grpc(url: str, authorities: Path | None = None) -> None:
        """Waits for a gRPC server to send its first HTTP/2 frame: a connection alone proves nothing behind a proxy."""
        parts = urllib.parse.urlsplit(url)
        port = parts.port or (443 if parts.scheme == "grpcs" else 80)
        for _ in range(60):
            try:
                with socket.create_connection((parts.hostname, port), timeout=5) as connection:
                    if parts.scheme == "grpcs":
                        context = ssl.create_default_context(cafile=str(authorities) if authorities else None)
                        context.set_alpn_protocols(["h2"])
                        connection = context.wrap_socket(connection, server_hostname=parts.hostname)
                    connection.sendall(b"PRI * HTTP/2.0\r\n\r\nSM\r\n\r\n" + b"\0\0\0\x04\0\0\0\0\0")
                    if connection.recv(9):  # any byte: the first frame of a server that is up
                        return
            except (OSError, ssl.SSLError):
                pass
            time.sleep(0.5)
        raise RuntimeError(f"the gRPC server at {url} did not answer")

    def stop(self) -> None:
        for process in reversed(self.processes):
            process.terminate()
            try:
                process.wait(timeout=10)
            except subprocess.TimeoutExpired:
                process.kill()
        if self.container:
            subprocess.run(["docker", "rm", "-f", self.container], capture_output=True, check=False)


class Launcher:
    """A launcher to compare: none, ccache, sccache or cppmcache."""

    def __init__(self, name: str, tool: str | None, work: Path, between_machines: bool = False, settings: list[str] | None = None) -> None:
        self.name = name
        self.tool = tool
        self.cache_dir = work / f"cache-{name}"
        self.env = dict(os.environ)
        # No user configuration may influence the measurement.
        for variable in list(self.env):
            if variable.startswith(("CCACHE_", "CPPMCACHE_", "SCCACHE_")):
                del self.env[variable]
        if name == "ccache":
            self.env["CCACHE_DIR"] = str(self.cache_dir)
            self.env["CCACHE_CONFIGPATH"] = str(work / "ccache.conf")
            self.env["CCACHE_BASEDIR"] = str(work / "trees")
        elif name == "sccache":
            self.env["SCCACHE_DIR"] = str(self.cache_dir)
            self.env["SCCACHE_CONF"] = str(work / "sccache.conf")
            self.env["SCCACHE_BASEDIRS"] = os.pathsep.join(str(work / "trees" / tree) for tree in ("a", "b"))
            self.env["SCCACHE_SERVER_PORT"] = str(free_port())
            self.env["SCCACHE_IDLE_TIMEOUT"] = "0"
        elif name == "cppmcache":
            self.env["CPPMCACHE_DIR"] = str(self.cache_dir)
            self.env["CPPMCACHE_BASEDIR"] = str(work / "trees")
            if between_machines:
                self.env["CPPMCACHE_COMPILERCHECK"] = "content"
        for setting in settings or []:
            variable, _, value = setting.partition("=")
            self.env[variable] = value

    def reset_cache(self) -> None:
        self.stop()
        shutil.rmtree(self.cache_dir, ignore_errors=True)
        if self.name == "sccache":
            # The server would keep a pipe open, and is not to be started by the first compilation.
            subprocess.run([self.tool, "--start-server"], env=self.env, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                           stderr=subprocess.DEVNULL, check=True)

    def stop(self) -> None:
        if self.name == "sccache":  # fails when no server runs
            subprocess.run([self.tool, "--stop-server"], env=self.env, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                           stderr=subprocess.DEVNULL, check=False)

    def cache_bytes(self) -> int | None:
        """Size of the files of the cache."""
        if not self.tool:
            return None
        return sum(path.stat().st_size for path in self.cache_dir.rglob("*") if path.is_file())

    def zero_stats(self) -> None:
        if self.tool:
            subprocess.run([self.tool, "-z"], env=self.env, capture_output=True, check=True)

    def stats(self) -> dict[str, int] | None:
        """Hits, misses and uncached compilations since the last reset to zero."""
        if not self.tool:
            return None
        if self.name == "sccache":
            return sccache_stats(json.loads(subprocess.run([self.tool, "--show-stats", "--stats-format=json"], env=self.env,
                                                           capture_output=True, text=True, check=True).stdout))
        raw = print_stats(self.tool, self.env)
        if self.name == "ccache":
            uncacheable = sum(raw.get(name, 0) for name in CCACHE_UNCACHEABLE)
            return {
                "hits": raw.get("direct_cache_hit", 0) + raw.get("preprocessed_cache_hit", 0),
                "misses": raw.get("cache_miss", 0),
                "uncached": uncacheable,
            }
        return {
            "hits": raw.get("hit", 0),
            "misses": raw.get("miss", 0),
            "uncached": raw.get("uncacheable", 0) + raw.get("passthrough", raw.get("bypass", 0)),
        }


def scenarios_for(launcher: str, skipped: list[str]) -> list[str]:
    return [key for key, _ in SCENARIOS if key not in skipped and launcher in APPLIES.get(key, (launcher,))]


def measure(launcher: Launcher, work: Path, args: argparse.Namespace) -> dict[str, dict]:
    """One round of the scenarios for one launcher. A scenario that could not run is "failed"."""
    checkouts = [work / "trees" / "a" / "source", work / "trees" / "b" / "source"]
    log = work / f"{launcher.name}.log"
    edited = checkouts[0] / args.edit
    original = edited.read_bytes()
    wanted = scenarios_for(launcher.name, args.skip_scenario)
    if args.baseline_cold_only and launcher.name == "none":
        wanted = ["cold"]

    def configure(checkout: Path) -> Path:
        # The build folder sits next to the sources in both checkouts, so that relative paths agree.
        build = checkout.parent / f"build-{launcher.name}"
        shutil.rmtree(build, ignore_errors=True)
        command = ["cmake", "-S", str(checkout), "-B", str(build), "-G", "Ninja", f"-DCMAKE_BUILD_TYPE={args.build_type}"]
        if launcher.tool:
            command.append(f"-DCMAKE_CXX_COMPILER_LAUNCHER={launcher.tool}")
        run(command + [argument.replace("{tree}", checkout.parent.as_posix()) for argument in args.cmake_arg], env=launcher.env, log=log)
        return build

    def timed_build(build: Path) -> dict:
        launcher.zero_stats()
        command = ["cmake", "--build", str(build)]
        if args.jobs:
            command += ["--parallel", str(args.jobs)]
        if args.target:
            command += ["--target", args.target]
        profile_log = work / "cppmcache-profile.log"
        env = launcher.env
        if args.profile and launcher.name == "cppmcache":
            profile_log.unlink(missing_ok=True)
            env = dict(launcher.env, CPPMCACHE_LOG=str(profile_log))
        started = time.monotonic()
        run(command, env=env, log=log)
        result = {"seconds": round(time.monotonic() - started, 2), "stats": launcher.stats(), "bmis": count_bmis(build)}
        if env is not launcher.env:
            result["profile"] = read_profile(profile_log)
        return result

    # A launcher that breaks the build is a result, not an accident: the scenarios it could not
    # complete are reported as failed, with the end of the log of the first one, and the
    # comparison goes on. The scenarios come in groups that depend on one another; a group that
    # fails does not prevent the next one, which starts from a build folder of its own, except the
    # first: without a populated cache the others measure nothing.
    results: dict[str, dict] = {}

    def group(keys: list[str], body) -> bool:
        wanted_here = [key for key in keys if key in wanted]
        if not wanted_here:
            return True
        try:
            body(lambda key, measured: results.__setitem__(key, measured) if key in wanted else None)
            return True
        except BuildFailed as failure:
            pending = [key for key in wanted_here if key not in results]
            if pending:
                results[pending[0]] = {"failed": True, "command": str(failure), "log": failure.tail}
            for key in pending[1:]:
                results[key] = {"failed": True}
            return False

    warm_build: list[Path] = []

    def first(record) -> None:
        build = configure(checkouts[0])
        measured = timed_build(build)
        measured["cache_bytes"] = launcher.cache_bytes()
        record("cold", measured)
        if "warm" not in wanted:
            return
        build = configure(checkouts[0])
        record("warm", timed_build(build))
        warm_build.append(build)

    def incremental(record) -> None:
        # In the build folder the warm scenario left. The edited state is built even when its time is
        # not reported, so that the revert has something to revert.
        build = warm_build[0]
        try:
            edited.write_bytes(original + b"\n// cppmcache benchmark edit\n")
            record("edit", timed_build(build))
        finally:
            edited.write_bytes(original)
        record("revert", timed_build(build))

    def inserted(record) -> None:
        # In the same build folder, whose objects are those of the original state.
        try:
            mark = b"\xef\xbb\xbf" if original.startswith(b"\xef\xbb\xbf") else b""
            edited.write_bytes(mark + b"// cppmcache benchmark edit\n" + original[len(mark):])
            record("insert", timed_build(warm_build[0]))
        finally:
            edited.write_bytes(original)

    def relocated(record) -> None:
        record("relocated", timed_build(configure(checkouts[1])))

    def require_remote_use(scenario: str, counters: tuple[str, ...], *, no_hits: bool = False, no_misses: bool = False) -> None:
        """A remote cache that fails costs a remote error and a local build, which would time as if it had worked.

        With `no_hits`, a build served by the remote cache is refused too: the server was not empty."""
        if not args.remote_url:
            return
        stats = print_stats(launcher.tool, launcher.env)
        if stats.get("remote_error", 0) or not any(stats.get(counter, 0) for counter in counters):
            sys.exit(f"{scenario}: the remote cache was not used ({stats.get('remote_error', 0)} remote errors, none of {', '.join(counters)}): "
                     "check the URL, the credentials and the certificate with CPPMCACHE_LOG")
        if no_misses and stats.get("miss", 0):
            sys.exit(f"{scenario}: {stats['miss']} compilations were not served by the remote cache, which lost part of what the cold build stored")
        if no_hits and stats.get("remote_hit", 0):
            sys.exit(f"{scenario}: {stats['remote_hit']} compilations were served by the remote cache, which the reset command left populated")

    def remote(record) -> None:
        server = CacheServer(args)
        launcher.env.update(server.env)
        try:
            if args.remote_role == "read":
                # Another machine populated the server. What it stored may not serve this one: that is
                # what is measured, and it is not published back, so that each round finds the same.
                launcher.env["CPPMCACHE_REMOTE_READ_ONLY"] = "1"
                launcher.reset_cache()
                result = timed_build(configure(checkouts[0]))
                require_remote_use("remote-warm", ("remote_hit", "remote_miss"))
                result["reasons"] = {name: number for name, number in print_stats(launcher.tool, launcher.env).items() if ":" in name}
                record("remote-warm", result)
                return
            # The first build populates the remote cache, whether or not it is reported.
            launcher.reset_cache()
            record("remote-cold", timed_build(configure(checkouts[0])))
            # With remote-cold skipped there may be no reset, and the server may already hold everything.
            if "remote-cold" in args.skip_scenario:
                require_remote_use("remote-cold", ("remote_store", "remote_hit"))
            else:
                require_remote_use("remote-cold", ("remote_store",), no_hits=True)
            if args.remote_role == "fill":
                return
            launcher.reset_cache()
            record("remote-warm", timed_build(configure(checkouts[0])))
            if "remote-warm" not in args.skip_scenario:
                require_remote_use("remote-warm", ("remote_hit",), no_misses=True)
        finally:
            for variable in server.env:
                del launcher.env[variable]
            launcher.env.pop("CPPMCACHE_REMOTE_READ_ONLY", None)
            server.stop()

    launcher.reset_cache()
    try:
        if group(["cold", "warm"], first):
            group(["edit", "revert"], incremental)
            group(["insert"], inserted)
            group(["relocated"], relocated)
            group(["remote-cold", "remote-warm"], remote)
        else:
            for key in wanted:
                results.setdefault(key, {"failed": True})
    finally:
        edited.write_bytes(original)
        launcher.stop()
    return results


def summarise(runs: list[dict]) -> dict:
    """Median, lowest and highest time of the rounds of one cell, and their counters."""
    completed = [run for run in runs if not run.get("failed")]
    summary: dict = {"runs": runs}
    if len(completed) < len(runs) or not runs:
        summary["failed"] = True
        return summary
    seconds = [run["seconds"] for run in completed]
    summary.update(median=round(statistics.median(seconds), 2), min=min(seconds), max=max(seconds))
    stats = [run["stats"] for run in completed]
    summary["stats"] = stats[0] if all(item == stats[0] for item in stats) else None
    summary["stats_vary"] = summary["stats"] is None and stats[0] is not None
    summary["bmis"] = completed[0]["bmis"]
    if completed[0].get("cache_bytes") is not None:
        summary["cache_bytes"] = round(statistics.median(run["cache_bytes"] for run in completed))
    profiles = [run["profile"] for run in completed if run.get("profile")]
    if profiles:
        # The round of median time stands for the others.
        median_run = sorted(completed, key=lambda run: run["seconds"])[len(completed) // 2]
        summary["profile"] = median_run.get("profile") or profiles[0]
    return summary


def combine(reports: list[dict]) -> dict:
    """One report of the rounds of several, which measured the same thing on machines of one kind."""
    merged = dict(reports[0], rounds=sum(report["rounds"] for report in reports))
    for key in ("label", "platform", "edit", "sccache_version", "cppmcache_version", "ccache_version", "settings"):
        if any(report.get(key) != reports[0].get(key) for report in reports):
            raise ValueError(f"the reports to combine do not agree on {key}")
    measured = [{name: set(cells) for name, cells in report["results"].items()} for report in reports]
    if any(cells != measured[0] for cells in measured):
        raise ValueError("the reports to combine do not have the same launchers and scenarios")
    merged["results"] = {
        name: {key: summarise([run for report in reports for run in report["results"][name][key]["runs"]]) for key in cells}
        for name, cells in reports[0]["results"].items()}
    return merged


def cold_regression(report: dict) -> str | None:
    """Why cppmcache's clean build with an empty cache is slower than ccache's, or None if it is not.

    A missing measurement is a reason too: the check cannot pass without being made.

    It is slower when its median exceeds ccache's by more than the widest of the ranges, that of the
    build with no launcher included, and by more than 2 % of ccache's median: a smaller difference is
    within what the rounds spread, and a few rounds on a shared runner understate that spread. The
    build with no launcher counts because it shows the noise of the machine alone."""
    results = report["results"]
    ccache, cppmcache = results.get("ccache", {}).get("cold"), results.get("cppmcache", {}).get("cold")
    if not ccache or ccache.get("failed"):
        return "no clean build with an empty cache through ccache to compare with"
    if not cppmcache or cppmcache.get("failed"):
        return "no clean build with an empty cache through cppmcache"
    measured = [ccache, cppmcache]
    none = results.get("none", {}).get("cold")
    if none and not none.get("failed"):
        measured.append(none)
    tolerance = max(0.02 * ccache["median"], *(cold["max"] - cold["min"] for cold in measured))
    excess = cppmcache["median"] - ccache["median"]
    if excess <= tolerance:
        return None
    return (f"clean build with an empty cache: cppmcache {cppmcache['median']:.1f} s against ccache {ccache['median']:.1f} s, "
            f"{excess:.1f} s slower, beyond the tolerance ({tolerance:.1f} s)")


def count(number: int, singular: str, plural: str) -> str:
    return f"{number} {singular if number == 1 else plural}"


def cell(result: dict | None, rounds: int) -> str:
    if result is None:
        return "–"
    if result.get("failed"):
        return "build failed"
    text = f"{result['median']:.1f} s"
    if rounds > 1:
        text += f" ({result['min']:.1f}–{result['max']:.1f})"
    if result.get("stats_vary"):
        return text + ", counts vary"
    stats = result.get("stats")
    if stats is None:
        return text
    parts = [count(stats["hits"], "hit", "hits"), count(stats["misses"], "miss", "misses")]
    if stats["uncached"]:
        parts.append(f"{stats['uncached']} not cached")
    return f"{text}, {', '.join(parts)}"


def bmi_notes(report: dict) -> list[str]:
    """Launchers whose clean build from the cache left fewer BMIs than a clean build that compiles."""
    notes = []
    for name, results in report["results"].items():
        cold, warm = results.get("cold"), results.get("warm")
        if cold and warm and not cold.get("failed") and not warm.get("failed") and warm["bmis"] < cold["bmis"]:
            notes.append(f"With {name}, the clean build served from the cache left {warm['bmis']} of the "
                         f"{cold['bmis']} module interfaces (BMIs) a compiling build writes.")
    return notes


def markdown(report: dict) -> str:
    names = list(report["results"])
    rounds = report["rounds"]
    titles = {"none": "No cache", "ccache": "ccache", "sccache": "sccache", "cppmcache": "cppmcache"}
    lines = [
        f"### Compiler cache comparison: {report['label']}",
        "",
        "| Scenario | " + " | ".join(titles[name] for name in names) + " |",
        "|---|" + "---:|" * len(names),
    ]
    for key, title in SCENARIOS:
        row = [cell(report["results"][name].get(key), rounds) for name in names]
        if all(text == "–" for text in row):
            continue
        lines.append(f"| {title.format(edit=report['edit'])} | " + " | ".join(row) + " |")
    if rounds > 1:
        summary = (f"Wall-clock time of `cmake --build`, median of {rounds} rounds, with the lowest and highest "
                   "time in brackets: a difference within those ranges is not significant.")
    else:
        summary = "Wall-clock time of `cmake --build`, one run per cell, so differences of a few per cent are noise."
    lines += [
        "",
        summary + " “Not cached” counts compilations the tool passed straight to the compiler. "
        "“Build failed” means the build did not complete with that launcher; "
        "“–” that the scenario does not apply.",
        "",
    ]
    remote = report.get("remote")
    if remote and any(report["results"].get("cppmcache", {}).get(key) for key in ("remote-cold", "remote-warm")):
        link = ("no proxy" if not (remote["delay_ms"] or remote["bandwidth_mbit"])
                else f"through tools/latency_proxy.py, {remote['delay_ms']:g} ms each way"
                + (f", {remote['bandwidth_mbit']:g} Mbit/s each way" if remote["bandwidth_mbit"] else ", unlimited bandwidth"))
        uploads = "compressed uploads" if remote.get("compression") else "uncompressed uploads"
        if remote["server"] == "external":
            place = "this machine" if remote.get("same_host") else "another host"
            lines += [f"Remote scenarios: a server on {place} over {remote['scheme']}, round trip "
                      + (f"{remote['round_trip_ms']:.1f} ms (median of 20 TCP connections)" if remote["round_trip_ms"] is not None else "not measured")
                      + f", {uploads}.", ""]
        else:
            server = "bazel-remote" if remote["server"] == "bazel-remote" else "the test server"
            lines += [f"Remote scenarios: {server} on this machine over {'https' if remote['tls'] else 'http'}, {link}, {uploads}.", ""]
        if remote.get("role") == "read":
            lines += ["The remote cache was populated by another machine, and this one published nothing.", ""]
            lines += reason_lines(report)
    sizes = [f"{titles[name]} {report['results'][name]['cold']['cache_bytes'] / 2**20:.0f} MiB" for name in names
             if report["results"][name].get("cold", {}).get("cache_bytes")]
    if sizes:
        lines += [f"Size of the cache after the first build: {', '.join(sizes)}.", ""]
    if report.get("settings"):
        lines += ["Settings of cppmcache besides its directory and base directory: "
                  + ", ".join(f"`{setting}`" for setting in report["settings"]) + ".", ""]
    for note in bmi_notes(report):
        lines += [note, ""]
    lines += profile_lines(report)
    return "\n".join(lines)


def reason_lines(report: dict) -> list[str]:
    """Why some units were not served by the remote cache that another machine populated."""
    rounds = report["results"]["cppmcache"]["remote-warm"]["runs"]
    reasons = rounds[-1].get("reasons")
    if not reasons:
        return []
    return ["What it did not serve, by reason, in the last round:", ""] + [f"- {number} × `{name}`" for name, number in reasons.items()] + [""]


def profile_lines(report: dict) -> list[str]:
    """Where cppmcache's own time went, scenario by scenario, when it was profiled."""
    results = report["results"].get("cppmcache", {})
    rows = []
    for key, title in SCENARIOS:
        profile = results.get(key, {}).get("profile")
        if not profile or not profile["calls"]:
            continue
        phases = profile["phases"]
        detail = ", ".join(f"{name} {seconds:.2f}" for name, seconds in phases.items()
                           if name not in ("own", "total", "compile") and seconds >= 0.005)
        rows.append(f"| {title.format(edit=report['edit'])} | {profile['calls']} | {phases.get('own', 0):.2f} s | "
                    f"{1000 * phases.get('own', 0) / profile['calls']:.1f} ms | {detail or '–'} |")
    if not rows:
        return []
    return [
        "Time of cppmcache itself, from `CPPMCACHE_LOG`, in the round of median time: the time of each call "
        "minus that of the compiler, summed over the calls, and the phases it went to, in seconds.",
        "",
        "| Scenario | Calls | Own time | Per call | Phases |",
        "|---|---:|---:|---:|---|",
        *rows,
        "",
    ]


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--source", type=Path, required=True, help="CMake project to build")
    parser.add_argument("--work", type=Path, required=True, help="work folder, emptied at the start")
    parser.add_argument("--cppmcache", required=True, help="cppmcache executable to measure")
    parser.add_argument("--ccache", default=shutil.which("ccache"), help="ccache executable (default: the one on the PATH)")
    parser.add_argument("--sccache", help="sccache executable; without it, sccache is not measured")
    parser.add_argument("--cppmcache-env", action="append", default=[], metavar="NAME=VALUE", help="setting of cppmcache, repeatable")
    parser.add_argument("--target", help="target to build (default: all)")
    parser.add_argument("--baseline-cold-only", action="store_true",
                        help="build without a launcher only once a round, since every build of it compiles everything")
    parser.add_argument("--edit", required=True, help="source file to modify, relative to --source")
    parser.add_argument("--label", default="", help="report title (default: name of the source folder)")
    parser.add_argument("--platform", default="", help="compiler and system in a few words, for summary tables")
    parser.add_argument("--build-type", default="Release")
    parser.add_argument("--jobs", type=int, default=0, help="number of parallel jobs (default: Ninja's)")
    parser.add_argument("--runs", type=int, default=1, help="number of rounds of every scenario (default: 1)")
    parser.add_argument("--cmake-arg", action="append", default=[], help="additional argument for cmake, repeatable; {tree} stands for the directory that holds a checkout and its build")
    parser.add_argument("--skip", action="append", default=[], choices=["none", "ccache"], help="launcher not to measure")
    parser.add_argument("--skip-scenario", action="append", default=[], choices=[key for key, _ in SCENARIOS],
                        help="scenario not to measure, repeatable; cold and warm always run, the others need them")
    parser.add_argument("--profile", action="store_true",
                        help="run cppmcache with CPPMCACHE_LOG and report where its own time went")
    parser.add_argument("--check-cold", action="store_true",
                        help="fail if cppmcache's clean build with an empty cache is slower than ccache's beyond the spread")
    parser.add_argument("--remote-server", choices=["test", "bazel-remote"], default="test",
                        help="server of the remote scenarios: the test server, or a bazel-remote started with Docker")
    parser.add_argument("--remote-url", help="a running server for the remote scenarios, on another host, instead of one started here")
    parser.add_argument("--remote-ca-cert", type=Path, help="with --remote-url, the PEM file of the root of its certificate")
    parser.add_argument("--remote-reset-command", help="with --remote-url, a shell command that empties the server, run before each round")
    parser.add_argument("--remote-role", choices=["both", "fill", "read"], default="both",
                        help="with --remote-url, measure one half of the remote scenarios on each of two machines: fill, then read")
    parser.add_argument("--remote-tls", action="store_true", help="the remote scenarios over https, with the test certificate")
    parser.add_argument("--remote-compression", action="store_true",
                        help="upload zstd-compressed blobs in the remote scenarios (CPPMCACHE_REMOTE_COMPRESSION=zstd)")
    parser.add_argument("--remote-delay-ms", type=float, default=0.0,
                        help="one-way delay between cppmcache and the server, through tools/latency_proxy.py")
    parser.add_argument("--remote-bandwidth-mbit", type=float, default=0.0,
                        help="bandwidth of each direction between cppmcache and the server, in Mbit/s (0: unlimited)")
    parser.add_argument("--output-json", type=Path)
    parser.add_argument("--output-markdown", type=Path)
    args = parser.parse_args()
    if any("=" not in setting for setting in args.cppmcache_env):
        parser.error("--cppmcache-env takes NAME=VALUE")
    if args.runs < 1:
        parser.error("--runs must be at least 1")
    if args.remote_url:
        if urllib.parse.urlsplit(args.remote_url).scheme not in ("http", "https", "grpc", "grpcs"):
            parser.error("--remote-url must be an http://, https://, grpc:// or grpcs:// URL")
        if args.remote_tls or args.remote_server != "test" or args.remote_delay_ms or args.remote_bandwidth_mbit:
            parser.error("--remote-url replaces --remote-server, --remote-tls, --remote-delay-ms and --remote-bandwidth-mbit")
        if args.remote_role == "read":
            if args.remote_reset_command:
                parser.error("--remote-role read measures what another machine stored: --remote-reset-command would delete it")
            if "remote-warm" in args.skip_scenario:
                parser.error("--remote-role read measures remote-warm only, which --skip-scenario leaves out")
            args.skip_scenario.append("remote-cold")
        elif args.remote_role == "fill":
            if "remote-cold" in args.skip_scenario:
                parser.error("--remote-role fill measures remote-cold only, which --skip-scenario leaves out")
            args.skip_scenario.append("remote-warm")
        if not args.remote_reset_command and "remote-cold" not in args.skip_scenario:
            parser.error("--remote-url needs --remote-reset-command, which empties the server before each round: without it remote-cold "
                         "would find what an earlier round stored (or --skip-scenario remote-cold)")
    elif args.remote_ca_cert or args.remote_reset_command or args.remote_role != "both":
        parser.error("--remote-ca-cert, --remote-reset-command and --remote-role need --remote-url")
    args.skip_scenario = [key for key in args.skip_scenario if key not in ("cold", "warm")]
    # The report contains non-ASCII punctuation; a Windows console defaults to a legacy code page.
    sys.stdout.reconfigure(encoding="utf-8")

    cppmcache = str(Path(args.cppmcache).resolve())
    work = args.work.resolve()
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)
    (work / "ccache.conf").write_text("")
    (work / "sccache.conf").write_text("")

    # Two copies of the sources: the script modifies a file, all the launchers see the same paths,
    # and the second copy stands for another checkout of the same commit.
    ignored = shutil.ignore_patterns("build*", ".git", "out", "__pycache__")
    for checkout in (work / "trees" / "a" / "source", work / "trees" / "b" / "source"):
        shutil.copytree(args.source.resolve(), checkout, symlinks=True, ignore=ignored)
    if not (work / "trees" / "a" / "source" / args.edit).is_file():
        sys.exit(f"--edit: {args.edit} is not a file of the project")
    # The dependencies fetched by CPM are downloaded only once, outside the checkouts.
    os.environ.setdefault("CPM_SOURCE_CACHE", str(work / "cpm"))

    launchers = [Launcher("none", None, work)]
    if args.ccache:
        launchers.append(Launcher("ccache", args.ccache, work))
    else:
        print("ccache not found: it is left out of the comparison", file=sys.stderr)
    if args.sccache:
        launchers.append(Launcher("sccache", str(Path(args.sccache).resolve()), work))
    launchers.append(Launcher("cppmcache", cppmcache, work, between_machines=args.remote_role != "both", settings=args.cppmcache_env))
    launchers = [launcher for launcher in launchers if launcher.name not in args.skip]

    rounds: dict[str, dict[str, list[dict]]] = {launcher.name: {} for launcher in launchers}
    for number in range(1, args.runs + 1):
        for launcher in launchers:
            print(f"round {number} of {args.runs}: measuring {launcher.name}...", file=sys.stderr, flush=True)
            for key, result in measure(launcher, work, args).items():
                rounds[launcher.name].setdefault(key, []).append(result)

    report = {
        "label": args.label or args.source.resolve().name,
        "platform": args.platform,
        "ccache_version": tool_version(args.ccache) if args.ccache and "ccache" not in args.skip else None,
        "sccache_version": tool_version(args.sccache) if args.sccache else None,
        "cppmcache_version": tool_version(cppmcache),
        "settings": args.cppmcache_env,
        "edit": args.edit,
        "rounds": args.runs,
        "remote": {
            "server": "external" if args.remote_url else args.remote_server,
            "scheme": urllib.parse.urlsplit(args.remote_url).scheme if args.remote_url else ("https" if args.remote_tls else "http"),
            "role": args.remote_role,
            "same_host": bool(args.remote_url and urllib.parse.urlsplit(args.remote_url).hostname in ("localhost", "127.0.0.1", "::1")),
            "round_trip_ms": MEASURED_LINK.get("round_trip_ms"),
            "tls": args.remote_tls or bool(args.remote_url and args.remote_url.startswith(("https://", "grpcs://"))),
            "compression": args.remote_compression,
            "delay_ms": args.remote_delay_ms,
            "bandwidth_mbit": args.remote_bandwidth_mbit,
        },
        "results": {name: {key: summarise(runs) for key, runs in cells.items()} for name, cells in rounds.items()},
    }
    text = markdown(report)
    print(text)
    if args.output_markdown:
        args.output_markdown.write_text(text, encoding="utf-8")
    if args.output_json:
        args.output_json.write_text(json.dumps(report, indent=2) + "\n")
    # The comparison is only meaningful if the reference build and cppmcache itself work, and sccache where it was asked for.
    broken = [name for name in ("none", "sccache", "cppmcache")
              if any(result.get("failed") for result in report["results"].get(name, {}).values())]
    if broken:
        print(f"build failed with: {', '.join(broken)}", file=sys.stderr)
        return 1
    if args.check_cold and (regression := cold_regression(report)):
        print(f"--check-cold: {regression}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
