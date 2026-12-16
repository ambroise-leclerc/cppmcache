#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Ambroise Leclerc

# Checks that the archive of a release was built by the Release workflow of this repository, from the
# tag of that release and, where the action is pinned to a commit, from that very commit: pinning the
# commit then pins the binary, with no digest written anywhere. The digests of a release cannot be in
# the commit that the release is built from; the attestation of its archives makes the link.
#
#   verify-provenance.sh <archive> <version>
#
# CPPMCACHE_SETUP_VERIFY      "auto", "required" or "false"
# CPPMCACHE_SETUP_ACTION_REF  the ref the action was used at, empty for a local one
# CPPMCACHE_SETUP_RELEASE     the release the action belongs to
# GH_TOKEN                    for gh, which reads the attestations
set -euo pipefail

archive="$1"
version="$2"
mode="${CPPMCACHE_SETUP_VERIFY:-auto}"
repository="ambroise-leclerc/cppmcache"

case "$mode" in
  false) echo "The provenance of the archive is not checked (verify-provenance: false)."; exit 0 ;;
  auto|required) ;;
  *) echo "::error::verify-provenance is '${mode}': give auto, required or false."; exit 1 ;;
esac

# The commit the action is pinned to, when the binary to install is the one of its own release.
pinned=""
if [[ "${CPPMCACHE_SETUP_ACTION_REF:-}" =~ ^[0-9a-fA-F]{40}$ ]] && [ "$version" = "${CPPMCACHE_SETUP_RELEASE:-}" ]; then
  pinned="$(printf '%s' "$CPPMCACHE_SETUP_ACTION_REF" | tr 'A-F' 'a-f')"
fi

# Where the check cannot be made, it is said, and it fails only if it was required.
not_made() {
  if [ "$mode" = "required" ]; then
    echo "::error::The provenance of the archive cannot be checked: $1."
    exit 1
  fi
  local unpinned=""
  if [ -n "$pinned" ]; then
    unpinned=" Pinning the commit of the action does not pin the binary here: give sha256sums."
  fi
  echo "::warning::The provenance of the archive was NOT checked: $1.${unpinned}"
  exit 0
}

command -v gh > /dev/null || not_made "gh is not installed, as in many container images"
help="$(gh attestation verify --help 2> /dev/null || true)"
case "$help" in
  *--source-digest*) ;;
  *) not_made "this gh cannot verify the commit of an attestation: a newer one is needed" ;;
esac
[ -n "${GH_TOKEN:-}" ] || not_made "there is no token for gh to read the attestations with"

arguments=(attestation verify "$archive" --repo "$repository"
  --signer-workflow "${repository}/.github/workflows/release.yml"
  --source-ref "refs/tags/v${version}")
if [ -n "$pinned" ]; then
  arguments+=(--source-digest "$pinned")
fi

# Tried again: the attestation is fetched from GitHub, and one transient error must not fail the job.
for attempt in 1 2 3; do
  if output="$(gh "${arguments[@]}" 2>&1)"; then
    echo "The archive was built by release.yml of ${repository} from ${pinned:-the tag v${version}}."
    exit 0
  fi
  if [ "$attempt" != 3 ]; then
    sleep "$((attempt * ${CPPMCACHE_SETUP_RETRY_SECONDS:-3}))"
  fi
done
printf '%s\n' "$output"
if [ -n "$pinned" ]; then
  echo "::error::The archive of cppmcache ${version} cannot be shown to be built from ${pinned}, the commit this action is pinned to. Pin the commit of a release (v${version}), or give sha256sums, or set verify-provenance: false."
else
  echo "::error::The archive of cppmcache ${version} cannot be shown to be built by the Release workflow of ${repository}. Give sha256sums, or set verify-provenance: false."
fi
exit 1
