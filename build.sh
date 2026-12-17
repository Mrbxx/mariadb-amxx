#!/usr/bin/env bash
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
SRC="${MARIADB_SRC:-$HERE}"
OUT="${MARIADB_OUT:-$HERE/out}"
FUZZ_SEED="${MARIADB_FUZZ_SEED:-$(od -An -N4 -tu4 /dev/urandom | tr -d ' ')}"
FUZZ_ITERS="${MARIADB_FUZZ_ITERS:-1000}"
COMMIT="${COMMIT:-$(git -C "$HERE" rev-parse HEAD)}"
EPOCH="${SOURCE_DATE_EPOCH:-$(git -C "$HERE" log -1 --format=%ct "$COMMIT")}"
REPO="${REPO:-AMXX/mariadb-amxx}"

STAGE="$(mktemp -d "$(dirname "$OUT")/.out.XXXXXX")"
chmod 755 "$STAGE"
trap 'rm -rf "$STAGE"' EXIT

echo "fuzz seed $FUZZ_SEED, $FUZZ_ITERS runs per target, commit $COMMIT"
docker buildx build --progress=plain --provenance=false \
  -f "$SRC/module.Dockerfile" \
  --build-arg FUZZ_SEED="$FUZZ_SEED" \
  --build-arg FUZZ_ITERS="$FUZZ_ITERS" \
  --build-arg SOURCE_DATE_EPOCH="$EPOCH" \
  --build-arg COMMIT="$COMMIT" \
  --build-arg REPO="$REPO" \
  --output "type=local,dest=$STAGE" \
  "$SRC"

rm -rf "$OUT"
mv "$STAGE" "$OUT"
trap - EXIT
grep -E '^==== ' "$OUT/tests.log"
ls -la "$OUT"
