#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Ambroise Leclerc
"""Deletes the caches of the cppmcache setup action that newer ones supersede.

Each run that saves stores an entry under a key of its own, `cppmcache-…-<run id>-<attempt>`, and only
the newest entry of a prefix is ever restored. Of each prefix, ref and version of actions/cache, the
newest entry is kept; with CPPMCACHE_PRUNE_UNUSED_DAYS it goes too once nothing has restored it for that
long, as the last cache of a compiler that is no longer used. Entries with other keys are not touched.

It reads GITHUB_API_URL, GITHUB_REPOSITORY and GITHUB_TOKEN, which needs `actions: write`.
"""

import datetime
import json
import os
import re
import sys
import time
import urllib.error
import urllib.parse
import urllib.request

# The key of the setup action: the platform, the compiler with the digest of its version, the
# cache-key input, then the run that saved it; "additions" first for what save-additions keeps. Anything else of the repository is left alone.
KEY = re.compile(r"^(cppmcache-(?:additions-)?(?:Linux|Windows|macOS)-(?:X86|X64|ARM|ARM64)-"
                 r"(?:any-compiler|[A-Za-z0-9._+-]+-[0-9a-f]{12})-.*-)(\d+)-(\d+)$")


def request(method, url, token):
    """The decoded answer of one call, tried again when the server fails."""
    for attempt in range(4):
        call = urllib.request.Request(url, method=method, headers={
            "Authorization": f"Bearer {token}",
            "Accept": "application/vnd.github+json",
            "X-GitHub-Api-Version": "2022-11-28",
        })
        try:
            with urllib.request.urlopen(call, timeout=60) as answer:
                body = answer.read()
                return json.loads(body) if body else {}
        except urllib.error.HTTPError as error:
            # Another run deleted it first.
            if method == "DELETE" and error.code == 404:
                return {}
            if error.code < 500 or attempt == 3:
                raise
        except urllib.error.URLError:
            if attempt == 3:
                raise
        time.sleep(2 ** attempt)


def caches(api, repository, token):
    """Every cache of the repository whose key starts as the setup action's do."""
    found = []
    page = 1
    while True:
        query = urllib.parse.urlencode({"key": "cppmcache-", "per_page": 100, "page": page})
        batch = request("GET", f"{api}/repos/{repository}/actions/caches?{query}", token).get("actions_caches", [])
        found += batch
        if len(batch) < 100:
            return found
        page += 1


def moment(text):
    # GitHub writes up to nine digits of a second, which datetime does not read before Python 3.11.
    return datetime.datetime.fromisoformat(re.sub(r"(\.\d+)?Z$", "+00:00", text))


def superseded(entries, unused_days, now):
    """The entries to delete, each with the reason."""
    groups = {}
    for entry in entries:
        match = KEY.match(entry["key"])
        if match:
            # A pull request's caches are its own: a newer one there supersedes nothing elsewhere.
            groups.setdefault((entry.get("ref"), entry.get("version"), match.group(1)), []).append(entry)
    result = []
    for group in groups.values():
        group.sort(key=lambda entry: (moment(entry["created_at"]), entry["id"]), reverse=True)
        result += [(entry, "a newer one supersedes it") for entry in group[1:]]
        newest = group[0]
        if unused_days is not None and now - moment(newest["last_accessed_at"]) > datetime.timedelta(days=unused_days):
            result.append((newest, f"not used for {unused_days} days"))
    return result


def main():
    api = os.environ.get("GITHUB_API_URL", "https://api.github.com")
    repository = os.environ["GITHUB_REPOSITORY"]
    token = os.environ["GITHUB_TOKEN"]
    days = os.environ.get("CPPMCACHE_PRUNE_UNUSED_DAYS", "").strip()
    dry_run = os.environ.get("CPPMCACHE_PRUNE_DRY_RUN", "false").strip() == "true"
    if days and not days.isdigit():
        print(f"::error::unused-days is '{days}': give a whole number of days, or nothing")
        return 1
    try:
        entries = caches(api, repository, token)
        doomed = superseded(entries, int(days) if days else None, datetime.datetime.now(datetime.timezone.utc))
        freed = 0
        for entry, reason in doomed:
            print(f"{'would delete' if dry_run else 'delete'} {entry['key']} on {entry.get('ref')}: {reason}")
            if not dry_run:
                request("DELETE", f"{api}/repos/{repository}/actions/caches/{entry['id']}", token)
            freed += entry.get("size_in_bytes", 0)
    except urllib.error.HTTPError as error:
        print(f"::error::GitHub answered {error.code} to {error.url.split('?')[0]}: the job needs 'permissions: actions: write'")
        return 1
    print(f"{len(doomed)} of {len(entries)} caches {'to delete' if dry_run else 'deleted'}, {freed / 1048576:.1f} MiB")
    return 0


if __name__ == "__main__":
    sys.exit(main())
