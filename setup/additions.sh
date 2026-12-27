#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Ambroise Leclerc
#
# What a job added to the cache directory it restored, for the setup and save actions (save-additions).
#
#   additions.sh list <cache>                         prints what the cache holds, before anything is added
#   additions.sh collect <cache> <list> <additions>   copies what is not in the list, prints the number of files
#   additions.sh merge <additions> <cache>            copies them into a cache, over what it holds
#
# The entries and what makes the next build faster are taken, not the counters, the measured size or the
# digests memoised by the dates of files, which no other checkout has. The files keep their dates, which
# are those of their last use.
set -euo pipefail

sha256() { if command -v sha256sum > /dev/null; then sha256sum "$@"; else shasum -a 256 "$@"; fi; }

# One line per file, "<digest> <path>". The name of a blob says what it holds; any other file may have
# been written again.
list() (
  cd "$1"
  export -f sha256
  {
    if [ -d cas ]; then find cas -type f | sed 's/^/blob /'; fi
    for kind in ac manifest inputs last search; do
      if [ -d "$kind" ]; then find "$kind" -type f -exec bash -c 'sha256 "$@"' sha256 {} +; fi
    done | sed 's/^\\\{0,1\}\([0-9a-f]*\) [ *]/\1 /'
  } | LC_ALL=C sort
)

# With GNU tar and bsdtar alike. Neither is given a path: GNU tar takes what precedes a colon for a host,
# and the backslashes of a Windows path for escapes.
copy() { (cd "$1" && tar -cf - -T -) < "$2" | (cd "$3" && tar -xf -); }

case "${1:-}" in
  list) list "$2" ;;
  collect)
    rm -rf "$4"
    mkdir -p "$4"
    names="$4.names"
    list "$2" | LC_ALL=C comm -13 "$3" - | cut -d ' ' -f 2- > "$names"
    if [ -s "$names" ]; then copy "$2" "$names" "$4"; fi
    wc -l < "$names" | tr -d ' '
    rm -f "$names"
    ;;
  merge)
    if [ -d "$2" ]; then
      names="$2.names"
      (cd "$2" && find . -type f) > "$names"
      if [ -s "$names" ]; then copy "$2" "$names" "$3"; fi
      rm -f "$names"
    fi
    ;;
  *) echo "usage: additions.sh list|collect|merge ..." >&2; exit 2 ;;
esac
