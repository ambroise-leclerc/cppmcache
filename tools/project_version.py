#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Ambroise Leclerc
"""The version of the project, as `cppmcache --version` and the name of an archive give it.

CMakeLists.txt holds it in two parts, since project() takes numbers only: `1.0.0`, and `rc.1` for the
release candidate 1.0.0-rc.1. Run as a program, it prints the version.
"""

import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent


def parse(text: str) -> str:
    """The version that the text of a CMakeLists.txt gives. Raises ValueError if it gives none, or one that is
    not that of a release: the Release workflow only starts on tags of these two forms."""
    number = re.findall(r"^project\(cppmcache VERSION (\S+)$", text, re.MULTILINE)
    candidate = re.findall(r'^set\(cppmcache_prerelease "([^"]*)"\)', text, re.MULTILINE)
    if len(number) != 1 or len(candidate) != 1:
        raise ValueError("cannot read the version from CMakeLists.txt")
    if not re.fullmatch(r"\d+\.\d+\.\d+", number[0]):
        raise ValueError(f"the version of the project is '{number[0]}': three numbers are expected")
    if not re.fullmatch(r"(rc\.[1-9]\d*)?", candidate[0]):
        raise ValueError(f"cppmcache_prerelease is '{candidate[0]}': rc.1, rc.2… or nothing is expected")
    return f"{number[0]}-{candidate[0]}" if candidate[0] else number[0]


def project_version() -> str:
    try:
        return parse((ROOT / "CMakeLists.txt").read_text(encoding="utf-8"))
    except ValueError as error:
        sys.exit(str(error))


if __name__ == "__main__":
    print(project_version())
