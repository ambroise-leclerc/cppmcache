#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Ambroise Leclerc
"""Checks that the setup action installs, by default, the release of the version of the project.

A release commit carries both: a workflow pinned to it then installs that release and no other.
"""

import pathlib
import re
import sys

root = pathlib.Path(__file__).resolve().parent.parent
project = re.search(r"project\(cppmcache VERSION (\d+\.\d+\.\d+)", (root / "CMakeLists.txt").read_text(encoding="utf-8"))
action = re.findall(r'CPPMCACHE_SETUP_RELEASE: "([^"]*)"', (root / "action.yml").read_text(encoding="utf-8"))
if not project or len(action) != 1:
    sys.exit("check_action_version: cannot read the version of the project or of the action")
if action[0] != project.group(1):
    sys.exit(f"action.yml installs {action[0]} by default, but the project is at {project.group(1)}: update CPPMCACHE_SETUP_RELEASE")
print(f"action.yml and the project are both at {action[0]}")
