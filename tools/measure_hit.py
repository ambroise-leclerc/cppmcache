#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Ambroise Leclerc
"""Times the hit of one unit that includes a few hundred headers.

The unit is generated: 260 headers in 26 directories, half of them given with -external:I or
-isystem, the standard library as headers and, with MSVC, windows.h. Each cppmcache given compiles
it once into an empty cache, then --hits times; the table holds the phases of the log, in
milliseconds: the miss, the first hit, and the median of those that follow.

    python tools/measure_hit.py --compiler cl build/cppmcache.exe
    python tools/measure_hit.py --compiler g++ old=/path/to/cppmcache new=build/cppmcache
"""

import argparse
import os
import pathlib
import statistics
import subprocess
import tempfile

STANDARD = (
    "algorithm any array atomic bitset charconv chrono complex concepts condition_variable deque exception "
    "filesystem format forward_list fstream functional future initializer_list iomanip iostream iterator limits "
    "list locale map memory memory_resource mutex new numbers numeric optional ostream queue random ranges ratio "
    "regex set shared_mutex span sstream stack stdexcept string string_view system_error thread tuple type_traits "
    "typeindex typeinfo unordered_map unordered_set utility valarray variant vector"
).split()


def generate(root: pathlib.Path, msvc: bool) -> list[str]:
    """Writes the unit and its headers, and returns the options that find them."""
    includes, flags = [], []
    for library in range(26):
        directory = root / f"lib{library:02}" / "include"
        (directory / f"lib{library:02}").mkdir(parents=True)
        external = library >= 13
        if msvc:
            flags.append(f"-external:I{directory}" if external else f"-I{directory}")
        else:
            flags += ["-isystem", str(directory)] if external else [f"-I{directory}"]
        for header in range(10):
            text = f"#pragma once\n#include <vector>\nnamespace lib{library} {{ inline int f{header}() {{ return {header}; }} }}\n"
            (directory / f"lib{library:02}" / f"h{header}.hpp").write_text(text)
            includes.append(f"#include <lib{library:02}/h{header}.hpp>\n")
    windows = "#define WIN32_LEAN_AND_MEAN\n#include <windows.h>\n" if msvc else ""
    standard = "".join(f"#include <{name}>\n" for name in STANDARD)
    (root / "unit.cpp").write_text(windows + standard + "".join(includes) + "int main() { return 0; }\n")
    return flags


def phases(line: str) -> tuple[str, dict[str, float]]:
    """The outcome of a line of CPPMCACHE_LOG and its times."""
    fields = line.split("\t")
    times = dict(item.split("=") for item in fields[4].split())
    return fields[1], {name: float(value) for name, value in times.items()}


def measure(cppmcache: pathlib.Path, compiler: str, hits: int, work: pathlib.Path) -> list[dict[str, float]]:
    msvc = pathlib.Path(compiler).stem.lower() == "cl"
    root = work / "project"
    flags = generate(root, msvc)
    if msvc:
        command = [compiler, "-nologo", "-std:c++latest", "-EHsc", "-O2", "-external:W0", *flags, "-c", "unit.cpp", "-Founit.obj"]
    else:
        command = [compiler, "-std=c++23", "-O2", *flags, "-c", "unit.cpp", "-o", "unit.o"]
    log = work / "log"
    environment = {name: value for name, value in os.environ.items() if not name.startswith("CPPMCACHE_")}
    environment |= {"CPPMCACHE_DIR": str(work / "cache"), "CPPMCACHE_LOG": str(log)}
    for _ in range(hits + 1):
        subprocess.run([str(cppmcache), *command], cwd=root, env=environment, check=True, stdout=subprocess.DEVNULL)
    lines = [phases(line) for line in log.read_text(encoding="utf-8", errors="replace").splitlines() if "total=" in line]
    outcomes = [outcome for outcome, _ in lines]
    if outcomes != ["miss"] + ["hit"] * hits:
        raise SystemExit(f"{cppmcache}: a miss then {hits} hits expected, got {outcomes}")
    return [times for _, times in lines]


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("binaries", nargs="+", help="cppmcache executables, each optionally as label=path")
    parser.add_argument("--compiler", required=True)
    parser.add_argument("--hits", type=int, default=9)
    arguments = parser.parse_args()
    if arguments.hits < 2:
        parser.error("--hits must be at least 2")
    print("| cppmcache | miss | of which shadows | first hit | of which match | later hits | of which match |")
    print("|---|---:|---:|---:|---:|---:|---:|")
    for given in arguments.binaries:
        label, separator, path = given.partition("=")
        if not separator:
            label, path = pathlib.Path(given).name, given
        with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as work:
            miss, first, *later = measure(pathlib.Path(path).resolve(), arguments.compiler, arguments.hits, pathlib.Path(work))
        median = {name: statistics.median(times[name] for times in later) for name in ("total", "match")}
        print(
            f"| {label} | {miss['total']:.0f} | {miss['shadows']:.0f} | {first['total']:.0f} | {first['match']:.0f} "
            f"| {median['total']:.0f} | {median['match']:.0f} |"
        )


if __name__ == "__main__":
    main()
