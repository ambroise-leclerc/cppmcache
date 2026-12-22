#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Ambroise Leclerc
"""What `compare_caches.py --check-cold` calls a regression, and what it takes for noise.

Run as: CheckCold.py <directory of compare_caches.py>
"""

import sys

sys.dont_write_bytecode = True
sys.path.insert(0, sys.argv[1])
import compare_caches  # noqa: E402  (found through the path above)


def regression(**launchers):
    """The verdict on the clean builds of each launcher, given as the seconds of its rounds."""
    results = {name: {"cold": compare_caches.summarise(
        [{"failed": True} if time is None else {"seconds": time, "stats": None, "bmis": 0} for time in rounds])}
        for name, rounds in launchers.items()}
    return compare_caches.cold_regression({"results": results})


def check(condition, message):
    if not condition:
        sys.exit(f"CheckCold.py: {message}")


# The GCC job of run 49212732620, 2026-12-14: the build with no launcher was as slow as cppmcache's.
ccache = [74.15, 74.27, 74.49]
cppmcache = [76.85, 77.21, 76.70]
check(regression(none=[74.74, 76.60, 79.19], ccache=ccache, cppmcache=cppmcache) is None, "noise is taken for a regression")
# The same two on a machine that was steady, or whose noise was not measured.
check(regression(none=[74.10, 74.20, 74.30], ccache=ccache, cppmcache=cppmcache), "a regression on a steady machine is not seen")
check(regression(ccache=ccache, cppmcache=cppmcache), "a regression is not seen without the build with no launcher")
check(regression(none=[None, 74.20, 74.30], ccache=ccache, cppmcache=cppmcache), "a failed build with no launcher hides a regression")
# Noise excuses no more than its own width.
check(regression(none=[74.74, 76.60, 79.19], ccache=ccache, cppmcache=[80.0, 80.1, 80.2]), "a regression wider than the noise is not seen")
check(regression(none=[74.2] * 3, ccache=ccache, cppmcache=[75.0, 75.1, 75.2]) is None, "less than 2 % is called a regression")
# The check cannot pass without being made.
check(regression(none=[74.2] * 3, cppmcache=cppmcache), "the check passes without ccache")
check(regression(none=[74.2] * 3, ccache=ccache, cppmcache=[None, 77.0, 77.0]), "the check passes when cppmcache's build failed")
print("CheckCold.py: passed")
