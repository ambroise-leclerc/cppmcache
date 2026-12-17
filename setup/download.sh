#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Ambroise Leclerc

# Downloads one file, trying again after an error that may be transient: a matrix of jobs makes many
# downloads, and one 504 must not fail one of them.
#
#   download.sh <url> <file> [curl options...]
#
# Exits with 0 once the file is there, 75 when every attempt met an error that may be transient, and 1
# for an error that another attempt would meet again, such as a release that does not exist.
#
# CPPMCACHE_SETUP_ATTEMPTS       how many times to try, 5 by default
# CPPMCACHE_SETUP_RETRY_SECONDS  the first wait, 2 by default, doubled after each attempt
#
# curl's own --retry leaves out a connection that is reset or cut, and --retry-all-errors also repeats
# a 404.
set -euo pipefail

url="$1"
file="$2"
shift 2
attempts="${CPPMCACHE_SETUP_ATTEMPTS:-5}"
delay="${CPPMCACHE_SETUP_RETRY_SECONDS:-2}"

if ! command -v curl > /dev/null; then
  echo "::error::curl is not installed, and the action downloads with it." >&2
  exit 1
fi

for ((attempt = 1; ; ++attempt)); do
  status=0
  # A transfer that stalls for a minute is given up, rather than held until the job times out.
  code="$(curl -fsSL --connect-timeout 30 --speed-limit 1 --speed-time 60 -w '%{http_code}' -o "$file" "$@" "$url")" || status=$?
  if [ "$status" = 0 ]; then
    exit 0
  fi
  rm -f "$file"
  # 22: the server answered with an error, which its code tells. The other errors named are those of the
  # network: a name or a proxy not resolved, a connection refused, cut, reset or too slow, a TLS
  # handshake interrupted. Any other one, such as a certificate that is refused, would come back.
  case "$status" in
    22)
      case "$code" in
        408|425|429|5??) ;;
        *) echo "::error::${url} cannot be downloaded: HTTP ${code}." >&2; exit 1 ;;
      esac ;;
    5|6|7|16|18|28|35|52|55|56|92) ;;
    *) echo "::error::${url} cannot be downloaded: curl failed with ${status}." >&2; exit 1 ;;
  esac
  if [ "$attempt" -ge "$attempts" ]; then
    echo "${url} cannot be downloaded: ${attempts} attempts failed, the last one with curl's error ${status} (HTTP ${code})." >&2
    exit 75
  fi
  echo "Attempt ${attempt} of ${attempts} failed (curl's error ${status}, HTTP ${code}): trying again in ${delay} s." >&2
  sleep "$delay"
  delay=$((delay * 2))
done
