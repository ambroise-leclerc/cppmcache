#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Ambroise Leclerc

# The decisions of setup/verify-provenance.sh, with a gh that records how it was called and answers as
# told. Run as: Provenance.sh <verify-provenance.sh> <work directory>
set -euo pipefail

script="$1"
work="$2"
rm -rf "$work"
mkdir -p "$work/bin" "$work/no-gh"
cat > "$work/bin/gh" <<'GH'
#!/usr/bin/env bash
if [ "$*" = "attestation verify --help" ]; then echo "      --source-digest string"; exit 0; fi
echo "$*" >> "$GH_LOG"
exit "${GH_STATUS:-0}"
GH
chmod +x "$work/bin/gh"
# A PATH that has what the script uses, and no gh.
for tool in bash tr sleep; do
  ln -s "$(command -v "$tool")" "$work/no-gh/$tool"
done

sha="F5257332B8B1DD3B8D12BCCE53B755C6956F606C"
lower="$(printf '%s' "$sha" | tr 'A-F' 'a-f')"
export CPPMCACHE_SETUP_RETRY_SECONDS=0 CPPMCACHE_SETUP_RELEASE="1.2.3" GH_TOKEN=token GH_LOG="$work/gh.log"

# check <expected status> <mode> <ref> <version> <PATH>: sets `output`
check() {
  local expected="$1" status=0
  : > "$GH_LOG"
  output="$(PATH="$5" CPPMCACHE_SETUP_VERIFY="$2" CPPMCACHE_SETUP_ACTION_REF="$3" "$BASH" "$script" archive.tar.gz "$4" 2>&1)" || status=$?
  if [ "$status" != "$expected" ]; then
    echo "mode $2, ref '$3', version $4: status $status, $expected expected: $output" >&2
    exit 1
  fi
}
fail() { echo "$1: $output / $(cat "$GH_LOG")" >&2; exit 1; }
path="$work/bin:$PATH"

check 0 auto "$sha" 1.2.3 "$path"
grep -q -- "--source-ref refs/tags/v1.2.3 --source-digest $lower" "$GH_LOG" || fail "a pinned commit is not required"
grep -q -- "--signer-workflow ambroise-leclerc/cppmcache/.github/workflows/release.yml" "$GH_LOG" || fail "the workflow is not required"
check 0 auto v1.2.3 1.2.3 "$path"
grep -q -- "--source-digest" "$GH_LOG" && fail "a tag is taken for a commit"
check 0 auto "$sha" 1.0.0 "$path"
grep -q -- "--source-digest" "$GH_LOG" && fail "another release is required to come from the commit of the action"
check 0 false "$sha" 1.2.3 "$path"
[ ! -s "$GH_LOG" ] || fail "verify-provenance: false calls gh"
GH_STATUS=1 check 1 auto "$sha" 1.2.3 "$path"
[ "$(grep -c verify "$GH_LOG")" = 3 ] || fail "a failure is not tried three times"
case "$output" in *"cannot be shown to be built from $lower"*) ;; *) fail "the failure does not name the commit" ;; esac
check 0 auto "$sha" 1.2.3 "$work/no-gh"
case "$output" in *"::warning::"*"NOT checked"*"give sha256sums"*) ;; *) fail "nothing says the check was not made" ;; esac
check 1 required "$sha" 1.2.3 "$work/no-gh"
GH_TOKEN="" check 1 required "" 1.2.3 "$path"
check 1 sometimes "" 1.2.3 "$path"
echo "provenance test passed"
