#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Ambroise Leclerc
#
# What setup/additions.sh takes out of a cache, and that a cache it is added to serves the build of the
# job that added it. Run as: Additions.sh <additions.sh> <cppmcache> <compiler> <work directory>
set -euo pipefail
script="$1" cppmcache="$2" compiler="$3" work="$4"
fail() { echo "Additions.sh: $1" >&2; exit 1; }

rm -rf "$work"
mkdir -p "$work/src"
cd "$work/src"
for variable in $(env | sed -n 's/^\(CPPMCACHE_[A-Z_]*\)=.*/\1/p'); do unset "$variable"; done
export CPPMCACHE_DIR
build() { # <cache> <expected hits> <expected misses>
  CPPMCACHE_DIR="$1"
  "$cppmcache" -z
  for unit in one two; do "$cppmcache" "$compiler" -c "$unit.cpp" -o "$unit.o"; done
  "$cppmcache" --print-stats > "$work/stats"
  grep -qx "hit$(printf '\t')$2" "$work/stats" && grep -qx "miss$(printf '\t')$3" "$work/stats" \
    || { cat "$work/stats" >&2; fail "the build of $1 does not have $2 hits and $3 misses"; }
}

echo 'inline int shared() { return 1; }' > shared.h
printf '#include "shared.h"\nint one() { return shared(); }\n' > one.cpp
echo 'int two() { return 2; }' > two.cpp
build "$work/default-branch" 0 2
cp -Rp "$work/default-branch" "$work/first"

# The first push changes a header.
bash "$script" list "$work/first" > "$work/list"
echo 'inline int shared() { return 3; }' > shared.h
build "$work/first" 1 1
count="$(bash "$script" collect "$work/first" "$work/list" "$work/additions")"
[ "$count" -gt 0 ] || fail "nothing was collected"
[ "$count" = "$(find "$work/additions" -type f | wc -l | tr -d ' ')" ] || fail "the count is not that of the files"
[ ! -e "$work/additions/stats" ] || fail "the counters were collected"
blobs() { find "$1/cas" -type f | wc -l | tr -d ' '; }
[ "$(blobs "$work/additions")" -lt "$(blobs "$work/first")" ] || fail "the blobs of the default branch were collected"

# The second push starts from the default branch and those additions, and adds nothing.
cp -Rp "$work/default-branch" "$work/second"
bash "$script" list "$work/second" > "$work/list"
bash "$script" merge "$work/additions" "$work/second"
build "$work/second" 2 0
# What the default branch does not hold is collected again, so that the last entry is enough.
bash "$script" collect "$work/second" "$work/list" "$work/again" > /dev/null
[ "$(blobs "$work/again")" = "$(blobs "$work/additions")" ] || fail "the second push does not keep what the first added"

# Without them, the second push compiles what the first did.
cp -Rp "$work/default-branch" "$work/without"
build "$work/without" 1 1

# A cache that got nothing, and additions that were never saved.
bash "$script" list "$work/default-branch" > "$work/list"
[ "$(bash "$script" collect "$work/default-branch" "$work/list" "$work/none")" = 0 ] || fail "something was collected from an unchanged cache"
bash "$script" merge "$work/none" "$work/second"
bash "$script" merge "$work/never" "$work/second"
mkdir -p "$work/empty"
[ -z "$(bash "$script" list "$work/empty")" ] || fail "an empty cache holds something"
echo "Additions.sh: passed"
