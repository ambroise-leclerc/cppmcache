#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Ambroise Leclerc
"""Writes the reports of tools/compare_caches.py into the README and docs/measurements.md.

The tables in those files are generated, not copied by hand. Each one sits between two markers:

    <!-- measurements:<block>:begin -->
    ...
    <!-- measurements:<block>:end -->

From a run of the Benchmark workflow, the reports are the artefacts named cache-comparison-*:

    tools/publish_measurements.py --run 12345678 --readme README.md --measurements docs/measurements.md

replaces the block "gain" of the README with one row per report, and the block "ci" of
docs/measurements.md with the full tables. From reports measured elsewhere:

    tools/publish_measurements.py --block local --where "a 24-core Ryzen 9 7900X, Ubuntu 26.04" \\
        --measurements docs/measurements.md gcc.json clang.json

replaces the block "local", which must have been added to the file, with the full tables, and says
on which machine they were measured.
"""

from __future__ import annotations

import argparse
import json
import re
import subprocess
import sys
import tempfile
from pathlib import Path

ORDER = ("gcc", "clang", "macos", "msvc")


def load_run(run: str, repository: str) -> tuple[list[dict], str]:
    """The reports of a CI run, in the order of ORDER, and a sentence that names the run."""
    view = json.loads(subprocess.run(
        ["gh", "run", "view", run, "--repo", repository, "--json", "headSha,url,createdAt"],
        capture_output=True, text=True, check=True).stdout)
    reports = []
    with tempfile.TemporaryDirectory() as folder:
        # Each artefact is downloaded into a folder of its own: without -D, gh 2.46 refuses an
        # artefact named on the command line as a "path traversal".
        for name in ORDER:
            target = Path(folder) / name
            status = subprocess.run(["gh", "run", "download", run, "--repo", repository, "-n", f"cache-comparison-{name}",
                                     "-D", str(target)], capture_output=True, text=True, check=False)
            if status.returncode != 0:
                print(f"no report for {name}: {status.stderr.strip()}", file=sys.stderr)
                continue
            reports += [json.loads(path.read_text(encoding="utf-8")) for path in sorted(target.glob("*.json"))]
    note = (f"run [{run}]({view['url']}) of commit `{view['headSha'][:7]}`, {view['createdAt'][:10]}, "
            "on GitHub's shared runners")
    return reports, note


def seconds(result: dict) -> str:
    return f"{result['median']:.1f} s"


def spread(result: dict) -> str:
    return f"{result['min']:.1f}–{result['max']:.1f}"


def ccache_cell(results: dict) -> str:
    warm = results.get("warm")
    if warm is None:
        return "–"
    if warm.get("failed"):
        return "build failed"
    text = seconds(warm)
    stats = warm.get("stats")
    if stats:
        total = stats["hits"] + stats["misses"] + stats["uncached"]
        text += f" ({stats['hits']} {'unit' if stats['hits'] == 1 else 'units'} of {total} cached)"
    elif warm.get("stats_vary"):
        text += " (counts vary between rounds)"
    if any(results.get(key, {}).get("failed") for key in ("edit", "revert")):
        text += ", then the build fails after an edit"
    return text


def gain_table(reports: list[dict], note: str) -> str:
    """The README's table: a clean build from an empty build directory, with a populated cache."""
    lines = [
        "| Project and compiler | No cache | ccache | cppmcache | Gain |",
        "|---|---:|---:|---:|---:|",
    ]
    rounds = sorted({report["rounds"] for report in reports})
    for report in reports:
        results = report["results"]
        none, cppm = results.get("none", {}).get("warm"), results.get("cppmcache", {}).get("warm")
        if not none or not cppm or none.get("failed") or cppm.get("failed"):
            continue
        platform = report.get("platform") or report["label"]
        ccache = ccache_cell(results["ccache"]) if "ccache" in results else "–"
        gain = none["median"] / cppm["median"] if cppm["median"] > 0 else 0
        lines.append(f"| cppmcache itself, {platform} | {seconds(none)} | {ccache} | **{seconds(cppm)}** | {gain:.0f}× |")
    rounds_text = " or ".join(str(number) for number in rounds)
    lines += [
        "",
        f"Medians of {rounds_text} rounds from {note}; the full tables, with the lowest and highest times, are in "
        "[docs/measurements.md](docs/measurements.md#from-ci).",
    ]
    return "\n".join(lines)


def full_tables(reports: list[dict], note: str) -> str:
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    from compare_caches import markdown  # noqa: PLC0415 - the sibling script is only needed here

    parts = [f"Measured by `tools/compare_caches.py`: {note}.", ""]
    for report in reports:
        versions = []
        if report.get("cppmcache_version"):
            versions.append(f"cppmcache {report['cppmcache_version']}")
        if report.get("ccache_version"):
            versions.append(f"ccache {report['ccache_version']}")
        text = markdown(report)
        if versions:
            text = text.replace("\n", f"\n\n{', '.join(versions)}.\n", 1)
        parts.append(text)
    return "\n".join(parts).rstrip() + "\n"


def replace_block(path: Path, block: str, content: str) -> None:
    text = path.read_text(encoding="utf-8")
    pattern = re.compile(rf"(<!-- measurements:{block}:begin -->\n).*?(<!-- measurements:{block}:end -->)", re.DOTALL)
    if not pattern.search(text):
        sys.exit(f"{path}: no block named {block!r}")
    path.write_text(pattern.sub(lambda match: match.group(1) + content.rstrip() + "\n" + match.group(2), text), encoding="utf-8")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("reports", nargs="*", type=Path, help="JSON reports of tools/compare_caches.py")
    parser.add_argument("--run", help="identifier of a CI run whose artefacts hold the reports")
    parser.add_argument("--repository", default="ambroise-leclerc/cppmcache")
    parser.add_argument("--where", help="where the reports given as files were measured")
    parser.add_argument("--block", default="ci", help="block of docs/measurements.md to replace (default: ci)")
    parser.add_argument("--readme", type=Path, help="README whose block 'gain' is replaced (CI runs only)")
    parser.add_argument("--measurements", type=Path, help="file whose block --block is replaced")
    args = parser.parse_args()
    if bool(args.run) == bool(args.reports):
        parser.error("give either --run or report files")
    if args.reports and not args.where:
        parser.error("--where is required with report files: say on which machine they were measured")
    if args.readme and not args.run:
        parser.error("the README is only regenerated from a CI run")
    sys.stdout.reconfigure(encoding="utf-8")

    if args.run:
        reports, note = load_run(args.run, args.repository)
    else:
        reports = [json.loads(path.read_text(encoding="utf-8")) for path in args.reports]
        note = args.where
    if not reports:
        sys.exit("no report found")

    if args.readme:
        replace_block(args.readme, "gain", gain_table(reports, note))
    if args.measurements:
        replace_block(args.measurements, args.block, full_tables(reports, note))
    if not args.readme and not args.measurements:
        print(gain_table(reports, note) if args.run else "")
        print(full_tables(reports, note))
    return 0


if __name__ == "__main__":
    sys.exit(main())
