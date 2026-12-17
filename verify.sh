#!/usr/bin/env bash
set -euo pipefail

NAMESPACE=mariadb-amxx-release
SIGNERS="$(cd "$(dirname "$0")" && pwd)/allowed_signers"

die() { echo "FAILED: $*" >&2; exit 1; }

[ $# -ge 2 ] || { echo "usage: $0 <manifest> <manifest.sig> [package.tar.gz]" >&2; exit 2; }
manifest="$1" sig="$2" package="${3:-}"
[ -f "$SIGNERS" ] || die "missing $SIGNERS"

ssh-keygen -Y verify -f "$SIGNERS" -I mariadb-amxx -n "$NAMESPACE" -s "$sig" < "$manifest" >/dev/null 2>&1 \
	|| die "signature does not match the mariadb-amxx release key"
[ "$(head -1 "$manifest")" = "mariadb-amxx-manifest 1" ] || die "unknown manifest format"
echo "signature OK: signed by the mariadb-amxx release key"
sed -n 's/^\(version\|tag\|commit\|date\) /  \1 /p' "$manifest"

[ -n "$package" ] || exit 0
name="$(basename "$package")"
line="$(awk -v n="$name" '$1 == "file" && $4 == n' "$manifest")"
[ -n "$line" ] || die "$name is not listed in the manifest"
read -r _ sha size _ <<<"$line"
[ "$(wc -c < "$package" | tr -d " ")" = "$size" ] || die "$name has the wrong size"
[ "$(sha256sum "$package" | cut -d' ' -f1)" = "$sha" ] || die "$name has the wrong SHA-256"
echo "package OK: $name matches the signed manifest"
