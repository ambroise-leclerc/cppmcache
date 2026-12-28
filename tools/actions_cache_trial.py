#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Ambroise Leclerc
"""What a compiler cache kept in the GitHub Actions cache costs and gives, one push after the other.

Run by the jobs of .github/workflows/actions-cache-trial.yml, not by hand:

    actions_cache_trial.py edit <stage> <checkout of WebFront>
        Changes the sources as that push of the trial does: "base" is the default branch, "push-1" adds a
        declaration to the header that every heavy unit includes, "push-2" also changes one test.
    actions_cache_trial.py result <output.json>
        Writes what the job measured, from its TRIAL_* variables and the counters of the tool.
    actions_cache_trial.py report <folder of results> [--delete]
        Adds the size of what each job left in the cache, from GitHub's API, and prints the table. With
        --delete, removes what this run stored, and nothing else.
"""

from __future__ import annotations

import argparse
import datetime
import hashlib
import json
import os
import subprocess
import sys
from pathlib import Path

HEADER = "include/webfront/WebFront.hpp"
TEST = "test/unit/TypeErasedFunctionTests.cpp"
STAGES = ("base", "push-1", "push-2")
SCCACHE_VERSION = "0.23.0"  # that of actions-cache-trial.yml
TITLES = {
    "sccache": "sccache, one entry per object",
    "directory": "cppmcache, its directory, saved by every run",
    "directory-additions": "cppmcache, its directory, saved by the default branch, and what the others add (`save-additions`)",
    "directory-base-only": "cppmcache, its directory, saved by the default branch only",
}


def edit(stage: str, checkout: Path) -> None:
    changes = {"base": {}, "push-1": {HEADER: "header"}, "push-2": {HEADER: "header", TEST: "test"}}[stage]
    for name, what in changes.items():
        path = checkout / name
        with path.open("ab") as file:  # fails on no file only through the check below
            if file.tell() == 0:
                sys.exit(f"{path} is not a file of the project")
            file.write(f"\nnamespace webfront::trial {{ inline constexpr int {what}OfThisPush = 1; }}\n".encode())


def counters(tool: str) -> dict[str, int]:
    from compare_caches import print_stats, sccache_stats  # noqa: PLC0415 - the sibling script is only needed here

    if tool == "sccache":
        printed = subprocess.run(["sccache", "--show-stats", "--stats-format=json"], capture_output=True, text=True, check=True).stdout
        return sccache_stats(json.loads(printed))
    raw = print_stats(os.environ["TRIAL_CPPMCACHE"], dict(os.environ))
    return {"hits": raw.get("hit", 0), "misses": raw.get("miss", 0), "uncached": raw.get("uncacheable", 0) + raw.get("passthrough", 0)}


def result(output: Path) -> None:
    def seconds(phase: str) -> float | None:
        start, end = os.environ.get(f"TRIAL_{phase}_START"), os.environ.get(f"TRIAL_{phase}_END")
        return round(float(end) - float(start), 1) if start and end else None

    tool = os.environ["TRIAL_TOOL"]
    # sccache reads and writes its entries during the build: neither can be timed apart.
    apart = tool != "sccache"
    output.write_text(json.dumps({
        "stage": os.environ["TRIAL_STAGE"], "tool": tool, "restore": seconds("RESTORE") if apart else None, "build": seconds("BUILD"),
        "save": seconds("SAVE") if apart else None, "stats": counters(tool), "started": float(os.environ["TRIAL_RESTORE_START"]),
        "ended": float(os.environ["TRIAL_SAVE_END"]),
    }, indent=2) + "\n", encoding="utf-8")


def api(*arguments: str) -> str:
    return subprocess.run(["gh", "api", *arguments], capture_output=True, text=True, check=True).stdout


def stored(entry: dict, results: list[dict], run: str) -> dict | None:
    """The job of this run that stored an entry of the cache, or None if it is not this run's."""
    if entry["key"].startswith(f"trial-{run}-"):
        return next((job for job in results if entry["key"] == f"trial-{run}-{job['tool'].removeprefix('directory-')}-{job['stage']}"), None)
    if of_run(entry, run):
        created = datetime.datetime.fromisoformat(entry["created_at"].replace("Z", "+00:00")).timestamp()
        # Its jobs follow one another.
        return next((job for job in results if job["tool"] == "sccache" and job["started"] - 5 <= created <= job["ended"] + 60), None)
    return None


def of_run(entry: dict, run: str) -> bool:
    """Whether this run stored an entry, a job that failed included, which left no result.

    The entries of sccache do not name the run, but their version is the digest of its own version and of
    SCCACHE_GHA_VERSION, which the workflow sets to the run."""
    if entry["key"].startswith("sccache/"):
        return entry["version"] == hashlib.sha256(f"sccache-v{SCCACHE_VERSION}-trial-{run}".encode()).hexdigest()
    return entry["key"].startswith(f"trial-{run}-")


def table(results: list[dict]) -> str:
    lines = ["| Cache | Push | Hits | Restore | Build | Save | Stored by the push |", "|---|---|---:|---:|---:|---:|---:|"]

    def time_of(job: dict, phase: str) -> str:
        return "–" if job[phase] is None else f"{job[phase]:.0f} s"

    for job in sorted(results, key=lambda job: (list(TITLES).index(job["tool"]), STAGES.index(job["stage"]))):
        stats = job["stats"]
        lines.append(f"| {TITLES[job['tool']]} | {job['stage']} | {stats['hits']} of {stats['hits'] + stats['misses']} | {time_of(job, 'restore')} "
                     f"| {time_of(job, 'build')} | {time_of(job, 'save')} | {job.get('bytes', 0) / 2**20:.0f} MiB in {job.get('entries', 0)} |")
    return "\n".join(lines) + "\n"


def report(folder: Path, delete: bool) -> None:
    results = [json.loads(path.read_text(encoding="utf-8")) for path in sorted(folder.rglob("*.json"))]
    repository, run, ref = (os.environ[name] for name in ("GITHUB_REPOSITORY", "GITHUB_RUN_ID", "GITHUB_REF"))
    pages = api("--paginate", "--slurp", f"repos/{repository}/actions/caches?per_page=100&ref={ref}")
    mine = []
    for page in json.loads(pages):
        for entry in page["actions_caches"]:
            if not of_run(entry, run):
                continue
            mine.append(entry["id"])
            job = stored(entry, results, run)
            if job is not None:
                job["bytes"] = job.get("bytes", 0) + entry["size_in_bytes"]
                job["entries"] = job.get("entries", 0) + 1
    print(table(results))
    print(json.dumps(results, indent=2), file=sys.stderr)
    if delete:
        for identifier in mine:
            subprocess.run(["gh", "api", "--silent", "-X", "DELETE", f"repos/{repository}/actions/caches/{identifier}"], check=False)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest="command", required=True)
    command = commands.add_parser("edit")
    command.add_argument("stage", choices=STAGES)
    command.add_argument("checkout", type=Path)
    commands.add_parser("result").add_argument("output", type=Path)
    command = commands.add_parser("report")
    command.add_argument("folder", type=Path)
    command.add_argument("--delete", action="store_true")
    args = parser.parse_args()
    sys.stdout.reconfigure(encoding="utf-8")
    if args.command == "edit":
        edit(args.stage, args.checkout)
    elif args.command == "result":
        result(args.output)
    else:
        report(args.folder, args.delete)
    return 0


if __name__ == "__main__":
    sys.exit(main())
