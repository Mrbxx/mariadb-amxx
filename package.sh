#!/usr/bin/env bash
set -euo pipefail

build="$1" src="$2" out="$3"
: "${SOURCE_DATE_EPOCH:?}" "${COMMIT:?}" "${REPO:?}"
[[ "$COMMIT" =~ ^[0-9a-f]{40}$ ]] || { echo "bad commit $COMMIT" >&2; exit 1; }
[[ "$SOURCE_DATE_EPOCH" =~ ^[1-9][0-9]*$ ]] || { echo "bad SOURCE_DATE_EPOCH $SOURCE_DATE_EPOCH" >&2; exit 1; }

version="$(sed -n 's/^#define MODULE_VERSION *"\([^"+]*\).*/\1/p' "$src/src/moduleconfig.h")"
[ -n "$version" ] || { echo "MODULE_VERSION not found" >&2; exit 1; }
tag="v$version"
package="mariadb-amxx-$tag.tar.gz"

root="$(mktemp -d)"
amxx="$root/addons/amxmodx"
install -D -m 0755 "$build/mysql_amxx_i386.so" "$amxx/modules/mysql_amxx_i386.so"
install -D -m 0644 "$src/test/mariadb_test.sma" "$amxx/scripting/mariadb_test.sma"
install -D -m 0644 "$build/mariadb_test.amxx" "$amxx/plugins/mariadb_test.amxx"
install -D -m 0644 "$src/test/mariadb_bench.sma" "$amxx/scripting/mariadb_bench.sma"
install -D -m 0644 "$build/mariadb_bench.amxx" "$amxx/plugins/mariadb_bench.amxx"
install -D -m 0644 "$src/LICENSE" "$amxx/licenses/mariadb-amxx/LICENSE"
install -D -m 0644 /opt/mariadb32/share/licenses/mariadb-connector-c/COPYING.LIB "$amxx/licenses/mariadb-amxx/mariadb-connector-c-LICENSE"
install -D -m 0644 /opt/openssl32/share/licenses/openssl/LICENSE "$amxx/licenses/mariadb-amxx/openssl-LICENSE"
find "$root" -type d -exec chmod 0755 {} +

tar --sort=name --mtime="@$SOURCE_DATE_EPOCH" --owner=0 --group=0 --numeric-owner --format=gnu \
	-C "$root" -cf - addons | gzip -n -9 > "$out/$package"
rm -rf "$root"

sha="$(sha256sum "$out/$package" | cut -d' ' -f1)"
size="$(stat -c %s "$out/$package")"
printf 'mariadb-amxx-manifest 1\nname mariadb-amxx\nversion %s\nrepo %s\ntag %s\ncommit %s\ndate %s\nfile %s %s %s\n' \
	"$version" "$REPO" "$tag" "$COMMIT" "$SOURCE_DATE_EPOCH" "$sha" "$size" "$package" > "$out/manifest"
cat "$out/manifest"
