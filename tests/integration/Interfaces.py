#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Ambroise Leclerc
"""The interfaces that docs/usage.md lists are those of the program and of the actions, neither more nor fewer.

    Interfaces.py <root of the repository> <cppmcache>

An interface that is renamed, removed or added without a word in the documentation fails here. The
environment variables are checked by Settings.cmake.
"""

import os
import pathlib
import re
import subprocess
import sys
import tempfile

root, cppmcache = pathlib.Path(sys.argv[1]), sys.argv[2]
usage = (root / "docs" / "usage.md").read_text(encoding="utf-8")


def section(title):
    """The text under a heading, up to the next heading of any level."""
    found = re.search(rf"^#+ {re.escape(title)}\n(.*?)(?=^#+ |\Z)", usage, re.DOTALL | re.MULTILINE)
    if not found:
        sys.exit(f"Interfaces.py: docs/usage.md has no section '{title}'")
    return found.group(1)


def same(what, actual, documented):
    if not actual:
        sys.exit(f"Interfaces.py: no {what} found")
    if set(actual) != set(documented):
        sys.exit(f"Interfaces.py: {what}: undocumented {sorted(set(actual) - set(documented))}, "
                 f"documented but absent {sorted(set(documented) - set(actual))}")


def run(*arguments):
    with tempfile.TemporaryDirectory() as cache:
        return subprocess.run([cppmcache, *arguments], env=dict(os.environ, CPPMCACHE_DIR=cache),
                              capture_output=True, text=True, encoding="utf-8", check=False)


def keys(file, block):
    """The names under `inputs:` or `outputs:` of an action."""
    found = re.search(rf"^{block}:\n(.*?)(?=^\S)", (root / file).read_text(encoding="utf-8"), re.DOTALL | re.MULTILINE)
    return re.findall(r"^  ([a-z0-9-]+):", found.group(1), re.MULTILINE) if found else []


stable = section("Stable interfaces").split("**Not stable.**")[0]

# The options, of cppmcache itself and of `run`.
help_text_all = run("--help").stdout
help_text = help_text_all.split("Settings of one compilation")[0]
option = r"(?<![\w-])--?[A-Za-z][a-z-]*"
command_line = stable[stable.index("- The command line:"):stable.index("- What `run`")]
same("options", re.findall(option, help_text), re.findall(option, command_line))
for name in re.findall(option, command_line):
    if name in ("--input", "--input-list", "--output", "--env", "--check"):
        continue
    status = run(name).returncode
    if status != 0:
        sys.exit(f"Interfaces.py: cppmcache {name} exits with {status}")
if run("--no-such-option").returncode != 2 or run("run", "--no-such-option").returncode != 2:
    sys.exit("Interfaces.py: an option that does not exist does not exit with 2")

# The settings of a command, in front of a compiler: --help and the documentation name the same keys,
# and another one is refused.
table = section("Settings of one compilation")
help_settings = help_text_all.split("Settings of one compilation")[1].split("Environment:")[0]
same("settings of a command", re.findall(r"\b([a-z_]+)=", help_settings), re.findall(r"^\| `([a-z_]+)`", table, re.MULTILINE))
if run("no_such_setting=1", cppmcache, "--version").returncode != 2:
    sys.exit("Interfaces.py: a setting that does not exist does not exit with 2")

# The names of --print-stats. The cache is empty: there is no reason among them.
statistics = section("Reading the statistics").split("| Name")[1]
same("names of --print-stats", [line.split("\t")[0] for line in run("--print-stats").stdout.splitlines()],
     re.findall(r"^\| `(\w+)`", statistics, re.MULTILINE))

# The outcomes and the phases of the log, as the sources write them.
sources = "".join(path.read_text(encoding="utf-8") for path in sorted((root / "src" / "cppmcache").glob("*.cppm")))
outcomes = {name for call in re.findall(r"\blog\(([^,;]*),", sources) for name in re.findall(r'"([a-z ]+)"', call)}
# Before the table of the phases, and without the example: `compile` is there the name of a phase.
log = re.sub(r"```.*?```", "", section("Reading the log").split("| Phase")[0], flags=re.DOTALL)
words = re.findall(r"^\| `(\w+)`", section("Reading the statistics").split("| Name")[0], re.MULTILINE)
same("outcomes of the log", outcomes, words + [name for name in re.findall(r"`([^`]*)`", log) if re.fullmatch("[a-z ]+", name) and name != "compile"])

# The actions.
setup = section("In GitHub Actions")
same("inputs of the setup action", keys("action.yml", "inputs"), re.findall(r"^\| `([a-z0-9-]+)`", setup, re.MULTILINE))
outputs = re.search(r"Its outputs are (.*?)\.\n", setup, re.DOTALL).group(1)
same("outputs of the setup action", keys("action.yml", "outputs"), re.findall(r"`([a-z-]+)`", outputs))
for action in ("save", "prune"):
    for name in keys(f"{action}/action.yml", "inputs"):
        if not re.search(rf"`?\b{name}\b(:|`)", setup):
            sys.exit(f"Interfaces.py: the input {name} of the {action} action is not documented")
print("Interfaces.py: passed")
