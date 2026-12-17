#!/usr/bin/env bash
set -euo pipefail

REMOTE=banlygit
BRANCH=main
GITHUB_REPO="${MARIADB_GITHUB_REPO:-Mrbxx/mariadb-amxx}"
GITHUB_TOKEN_FILE="${MARIADB_GITHUB_TOKEN_FILE:-$HOME/.config/github/mariadb-amxx-token}"
NAME=mariadb-amxx
HERE="$(cd "$(dirname "$0")" && pwd)"
CONFIG="src/moduleconfig.h"

if [ -t 1 ]; then
	BOLD=$'\e[1m' DIM=$'\e[2m' RED=$'\e[31m' GREEN=$'\e[32m' YELLOW=$'\e[33m' RESET=$'\e[0m'
else
	BOLD='' DIM='' RED='' GREEN='' YELLOW='' RESET=''
fi

die() { echo "${RED}error: $*${RESET}" >&2; exit 1; }
ask() { local a; read -r -p "$1" a || die "no input"; printf '%s' "$a"; }

valid() { [[ "$1" =~ ^[0-9]+\.[0-9]+\.[0-9]+(-[0-9A-Za-z]+\.[0-9]+)?$ ]]; }

newer() {
	local a="$1" b="$2" ab="${1%%-*}" bb="${2%%-*}"
	[ "$a" != "$b" ] || return 1
	if [ "$ab" != "$bb" ]; then
		[ "$(printf '%s\n%s\n' "$ab" "$bb" | sort -V | tail -1)" = "$ab" ]
		return
	fi
	[ "$a" = "$ab" ] && return 0
	[ "$b" = "$bb" ] && return 1
	[ "$(printf '%s\n%s\n' "${a#*-}" "${b#*-}" | sort -V | tail -1)" = "${a#*-}" ]
}

bump() {
	local v="$1" kind="$2" ma mi pa
	IFS=. read -r ma mi pa <<<"$v"
	case "$kind" in
		patch) echo "$ma.$mi.$((pa + 1))" ;;
		minor) echo "$ma.$((mi + 1)).0" ;;
		major) echo "$((ma + 1)).0.0" ;;
	esac
}

latest() {
	local filter="$1" best="" t v
	for t in $(git tag -l 'v*'); do
		v="${t#v}"
		valid "$v" || continue
		case "$filter" in
			stable) [ "$v" = "${v%%-*}" ] || continue ;;
			*) [[ "$v" == *-"$filter".* ]] || continue ;;
		esac
		if [ -z "$best" ] || newer "$v" "$best"; then best="$v"; fi
	done
	printf '%s' "$best"
}

check_next() {
	local v="$1" t
	valid "$v" || { echo "bad version $v (X.Y.Z or X.Y.Z-beta.N)"; return; }
	git rev-parse -q --verify "refs/tags/v$v" >/dev/null && { echo "tag v$v already exists"; return; }
	for t in $(git tag -l 'v*'); do
		valid "${t#v}" || continue
		newer "$v" "${t#v}" || { echo "v$v is not newer than $t"; return; }
	done
}

cd "$HERE"
URL="$(git remote get-url "$REMOTE")"
HOST="$(printf '%s' "$URL" | sed -E 's#^(https://[^/]+)/.*#\1#')"
REPO="$(printf '%s' "$URL" | sed -E 's#^https://[^/]+/(.*)\.git$#\1#; s#^https://[^/]+/(.*)$#\1#')"

github_release() {
	local tag="$1" package="mariadb-amxx-$1.tar.gz" gh_token dir commit id f
	gh_token="$(tr -d '\n' < "$GITHUB_TOKEN_FILE")" || return 1
	gh() {
		local method="$1" url="$2"
		shift 2
		curl -fsS -X "$method" -H "Authorization: Bearer $gh_token" -H "Accept: application/vnd.github+json" -H "X-GitHub-Api-Version: 2022-11-28" "$@" "$url"
	}
	if gh GET "https://api.github.com/repos/$GITHUB_REPO/releases/tags/$tag" -o /dev/null 2>/dev/null; then
		echo "  GitHub release $tag already exists"
		return 0
	fi
	dir="$(mktemp -d)"
	curl -fsS -o "$dir/release.json" "$HOST/api/v1/repos/$REPO/releases/tags/$tag" || { echo "  no release $tag on BanlyGit"; return 1; }
	python3 -c '
import json, sys
r = json.load(open(sys.argv[1]))
if r["draft"]:
    sys.exit("  release " + sys.argv[2] + " is still a draft on BanlyGit")
' "$dir/release.json" "$tag" || return 1
	for f in "$package" manifest manifest.sig tests.log; do
		curl -fsSL -o "$dir/$f" "$HOST/$REPO/releases/download/$tag/$f" || { echo "  cannot download $f"; return 1; }
	done
	"$HERE/verify.sh" "$dir/manifest" "$dir/manifest.sig" "$dir/$package" >/dev/null || { echo "  $tag does not verify"; return 1; }
	commit="$(git rev-parse "$tag^{commit}")"
	echo "  waiting for the push mirror to bring $tag to GitHub"
	for _ in $(seq 1 36); do
		[ "$(git ls-remote "https://github.com/$GITHUB_REPO.git" "refs/tags/$tag" | cut -f1)" = "$commit" ] && break
		sleep 5
	done
	[ "$(git ls-remote "https://github.com/$GITHUB_REPO.git" "refs/tags/$tag" | cut -f1)" = "$commit" ] || { echo "  $tag is not on GitHub yet"; return 1; }
	python3 -c '
import json, sys
r = json.load(open(sys.argv[1]))
body = (r["body"] or "").strip()
note = "Built, tested and signed on BanlyGit: " + sys.argv[2] + "\n\nCheck the package before use: " + chr(96) + "./verify.sh manifest manifest.sig " + sys.argv[3] + chr(96)
print(json.dumps({"tag_name": sys.argv[4], "name": sys.argv[4], "body": (body + "\n\n" if body else "") + note, "draft": True, "prerelease": r["prerelease"]}))
' "$dir/release.json" "$HOST/$REPO/releases/tag/$tag" "$package" "$tag" > "$dir/create.json"
	id="$(gh POST "https://api.github.com/repos/$GITHUB_REPO/releases" -H "Content-Type: application/json" -d @"$dir/create.json" \
		| python3 -c 'import json, sys; print(json.load(sys.stdin)["id"])')" || { echo "  cannot create the GitHub release"; return 1; }
	for f in "$package" manifest manifest.sig tests.log; do
		gh POST "https://uploads.github.com/repos/$GITHUB_REPO/releases/$id/assets?name=$f" -H "Content-Type: application/octet-stream" \
			--data-binary @"$dir/$f" -o /dev/null || { echo "  cannot upload $f, the GitHub release stays a draft"; return 1; }
	done
	gh PATCH "https://api.github.com/repos/$GITHUB_REPO/releases/$id" -H "Content-Type: application/json" -d '{"draft":false}' -o /dev/null \
		|| { echo "  cannot publish the GitHub release"; return 1; }
	rm -rf "$dir"
	echo "  ${GREEN}released on GitHub: https://github.com/$GITHUB_REPO/releases/tag/$tag${RESET}"
}

if [ "${1:-}" = github ]; then
	[ $# -eq 2 ] || die "usage: $0 github TAG"
	[ -r "$GITHUB_TOKEN_FILE" ] || die "no GitHub token in $GITHUB_TOKEN_FILE"
	git fetch -q "$REMOTE" --tags
	github_release "v${2#v}" || die "GitHub release failed"
	exit 0
fi

[ "$(git rev-parse --abbrev-ref HEAD)" = "$BRANCH" ] || die "not on $BRANCH"
RELEASE_TOOLS="${BANLY_RELEASE_TOOLS:-$(git config --get release.tools || true)}"
[ -n "$RELEASE_TOOLS" ] || die "set the release-tools path once: git config release.tools /path/to/release-tools"
SIGNER="${MARIADB_SIGNER:-yubikey}"
python3 -c '
import sys
sys.path.insert(0, sys.argv[1])
from banly_release import keys
if sys.argv[2] == "yubikey" and not keys.yubikey_present():
    sys.exit("connect exactly one YubiKey (or set MARIADB_SIGNER=backup)")
if sys.argv[2] == "backup":
    import os
    if not os.path.isfile(keys.BACKUP_KEY):
        sys.exit("backup key not found: " + keys.BACKUP_KEY)
if sys.argv[2] not in ("yubikey", "backup"):
    sys.exit("MARIADB_SIGNER must be yubikey or backup")
' "$RELEASE_TOOLS" "$SIGNER" || die "signer $SIGNER is not ready (release-tools: $RELEASE_TOOLS)"
TOKEN="$(printf 'url=%s\n\n' "$HOST" | git credential fill 2>/dev/null | sed -n 's/^password=//p' || true)"
[ -n "$TOKEN" ] || die "no git credentials for $HOST"
api() {
	local method="$1" path="$2"
	if [ $# -ge 3 ]; then
		curl -fsS -X "$method" -H "Authorization: token $TOKEN" -H "Content-Type: application/json" -d "$3" "$HOST/api/v1/repos/$REPO$path"
	else
		curl -fsS -X "$method" -H "Authorization: token $TOKEN" "$HOST/api/v1/repos/$REPO$path"
	fi
}
echo "${DIM}fetching $REMOTE${RESET}"
git fetch -q "$REMOTE" "$BRANCH" --tags
git merge-base --is-ancestor "$REMOTE/$BRANCH" HEAD || die "$BRANCH is behind $REMOTE/$BRANCH, pull first"
AHEAD="$(git rev-list --count "$REMOTE/$BRANCH..HEAD")"

CURRENT="$(sed -n 's/^#define MODULE_VERSION *"\([^"+]*\).*/\1/p' "$CONFIG")"
[ -n "$CURRENT" ] || die "MODULE_VERSION not found in $CONFIG"
STABLE="$(latest stable)"
BETA="$(latest beta)"
LAST_TAG=""
for t in "$STABLE" "$BETA"; do
	[ -n "$t" ] || continue
	if [ -z "$LAST_TAG" ] || newer "$t" "${LAST_TAG#v}"; then LAST_TAG="v$t"; fi
done
BASE="${STABLE:-${CURRENT%%-*}}"

labels=() versions=()
add() { [ -z "$(check_next "$2")" ] || return 0; local v; for v in "${versions[@]}"; do [ "$v" != "$2" ] || return 0; done; labels+=("$1"); versions+=("$2"); }
[ -n "$LAST_TAG" ] || add "first release" "$CURRENT"
if [ -n "$BETA" ] && { [ -z "$STABLE" ] || newer "$BETA" "$STABLE"; }; then
	add "promote beta $BETA to stable" "${BETA%%-*}"
	add "next beta of ${BETA%%-*}" "${BETA%%-*}-beta.$(( ${BETA##*.} + 1 ))"
fi
for k in patch minor major; do add "$k" "$(bump "$BASE" "$k")"; done
for k in patch minor major; do add "beta of next $k" "$(bump "$BASE" "$k")-beta.1"; done

printf '\n%s%s%s  (last stable %s, beta %s, MODULE_VERSION %s, %s unpushed commit(s))\n' \
	"$BOLD" "$NAME" "$RESET" "${STABLE:--}" "${BETA:--}" "$CURRENT" "$AHEAD"

VERSION=""
if [ $# -ge 1 ]; then
	VERSION="${1#v}"
	err="$(check_next "$VERSION")"
	[ -z "$err" ] || die "$err"
else
	for i in "${!versions[@]}"; do
		printf '   [%d] %-14s %s%s%s\n' "$((i + 1))" "${versions[$i]}" "$DIM" "${labels[$i]}" "$RESET"
	done
	echo "   [c] custom   [q] quit"
	while :; do
		a="$(ask '   > ')"
		case "$a" in
			q|Q) echo "cancelled"; exit 0 ;;
			c|C) v="$(ask '   version: ')"; v="${v#v}" ;;
			*) [[ "$a" =~ ^[0-9]+$ ]] && [ "$a" -ge 1 ] && [ "$a" -le "${#versions[@]}" ] || continue
			   v="${versions[$((a - 1))]}" ;;
		esac
		err="$(check_next "$v")"
		if [ -n "$err" ]; then echo "   ${RED}$err${RESET}"; continue; fi
		VERSION="$v"
		break
	done
fi
TAG="v$VERSION"
PACKAGE="mariadb-amxx-$TAG.tar.gz"

INCLUDE=n
MSG=""
if [ -n "$(git status --porcelain)" ]; then
	printf '\n%s%s: uncommitted changes%s\n' "$BOLD" "$NAME" "$RESET"
	git status --porcelain | while IFS= read -r line; do
		code="${line:0:2}" file="${line:3}"
		if [ "$code" = "??" ]; then printf '  %snew  %s%s\n' "$YELLOW" "$file" "$RESET"
		else printf '  %-3s  %s\n' "$(echo "$code" | tr -d ' ')" "$file"; fi
	done
	while :; do
		a="$(ask 'Include them in the release? [y]es / [n]o, release without them / [q]uit: ')"
		case "$a" in y|Y|n|N) INCLUDE="${a,,}"; break ;; q|Q) echo "cancelled"; exit 0 ;; esac
	done
	if [ "$INCLUDE" = n ] && [ -n "$(git status --porcelain -- "$CONFIG")" ]; then
		die "$CONFIG has uncommitted changes, they must be committed to release"
	fi
	if [ "$INCLUDE" = y ]; then
		MSG="$(ask "Commit message [Update $NAME]: ")"
		MSG="${MSG:-Update $NAME}"
	fi
fi

RANGE="${LAST_TAG:+$LAST_TAG..}HEAD"
COUNT="$(git rev-list --count "$RANGE")"
printf '\n  %s%s: %s commit(s) since %s%s\n' "$BOLD" "$NAME" "$COUNT" "${LAST_TAG:-the start}" "$RESET"
ME="$(git config user.name || true)"
git log --format='%h%x09%an%x09%s' -n 20 "$RANGE" | while IFS=$'\t' read -r sha author subject; do
	if [ "$author" = "$ME" ]; then printf '    %s  %-16s %s\n' "$sha" "$author" "$subject"
	else printf '    %s  %s%-16s%s %s\n' "$sha" "$YELLOW" "$author" "$RESET" "$subject"; fi
done
if [ "$INCLUDE" = y ]; then printf '    %snew commit: %s%s\n' "$DIM" "$MSG" "$RESET"; fi
if [ "$CURRENT" != "$VERSION" ]; then printf '    %snew commit: %s (MODULE_VERSION %s -> %s)%s\n' "$DIM" "$TAG" "$CURRENT" "$VERSION" "$RESET"; fi
echo

FROM="${LAST_TAG:-$(git hash-object -t tree /dev/null)}"
while :; do
	a="$(ask "Release $NAME $TAG? type 'yes', 'd' to see the code changes: ")"
	if [ "$a" = d ] || [ "$a" = D ]; then
		if [ "$INCLUDE" = y ]; then git diff "$FROM"; else git diff "$FROM" HEAD; fi
		continue
	fi
	[ "$a" = yes ] || { echo "cancelled"; exit 0; }
	break
done

if [ "$INCLUDE" = y ]; then
	git add -A
	git commit -q -m "$MSG"
	echo "  ${GREEN}committed $(git rev-parse --short HEAD)${RESET}"
fi
if [ "$CURRENT" != "$VERSION" ]; then
	sed -i "s/^\(#define MODULE_VERSION *\"\)$CURRENT/\1$VERSION/" "$CONFIG"
	git commit -q -m "$TAG" -- "$CONFIG"
	echo "  ${GREEN}committed $(git rev-parse --short HEAD) ($TAG)${RESET}"
fi

git push -q "$REMOTE" "$BRANCH"
git tag "$TAG"
git push -q "$REMOTE" "$TAG"
echo "  ${GREEN}pushed $BRANCH and $TAG${RESET}"
case "$VERSION" in *-*) PRE=true ;; *) PRE=false ;; esac
sleep 10
RID="$(api POST /releases "{\"tag_name\":\"$TAG\",\"name\":\"$TAG\",\"draft\":true,\"prerelease\":$PRE,\"body\":\"\"}" \
	| python3 -c 'import json, sys; print(json.load(sys.stdin)["id"])')" || die "cannot create the draft release for $TAG"
keep_draft() {
	local state
	state="$(api GET "/releases/$RID" | python3 -c 'import json, sys; print("draft" if json.load(sys.stdin)["draft"] else "published")')" || return 0
	if [ "$state" = published ]; then
		api PATCH "/releases/$RID" '{"draft":true}' >/dev/null && echo "  ${YELLOW}Forgejo published the empty release, moved it back to draft${RESET}"
	fi
}
for _ in 1 2 3 4 5; do keep_draft; sleep 2; done
echo "  ${GREEN}draft release $RID created, CI uploads the build into it${RESET}"

WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT
mkdir "$WORK/src"
git archive "$TAG" | tar -x -C "$WORK/src"
echo "${DIM}building $TAG locally (log: $WORK/build.out), CI builds it at the same time${RESET}"
if ! MARIADB_SRC="$WORK/src" MARIADB_OUT="$WORK/out" MARIADB_FUZZ_ITERS=200 \
	COMMIT="$(git rev-parse "$TAG^{commit}")" SOURCE_DATE_EPOCH="$(git log -1 --format=%ct "$TAG")" \
	"$HERE/build.sh" > "$WORK/build.out" 2>&1; then
	tail -30 "$WORK/build.out"
	trap - EXIT
	die "local build failed, the draft stays unsigned (log kept in $WORK/build.out)"
fi
grep -E '^==== .*(passed|violations)' "$WORK/out/tests.log" | sed 's/^/  /'

echo "${DIM}waiting for CI to upload the build into draft $RID${RESET}"
READY=""
for _ in $(seq 1 120); do
	READY="$(api GET "/releases/$RID" | python3 -c '
import json, sys
need = set(sys.argv[1:])
print("yes" if need <= {a["name"] for a in json.load(sys.stdin)["assets"]} else "")
' "$PACKAGE" manifest tests.log || true)"
	[ -z "$READY" ] || break
	keep_draft
	state="$(api GET "/actions/tasks?limit=20" | python3 -c '
import json, sys
for t in json.load(sys.stdin)["workflow_runs"]:
    if t["head_branch"] == sys.argv[1]:
        print(t["status"]); break
' "$TAG" || true)"
	case "$state" in failure|cancelled|skipped) die "CI $state for $TAG, see $HOST/$REPO/actions" ;; esac
	sleep 10
done
[ -n "$READY" ] || die "timed out waiting for the CI build of $TAG, see $HOST/$REPO/actions"

mkdir "$WORK/ci"
for f in manifest "$PACKAGE"; do
	curl -fsSL -H "Authorization: token $TOKEN" -o "$WORK/ci/$f" "$HOST/$REPO/releases/download/$TAG/$f" \
		|| curl -fsSL -H "Authorization: token $TOKEN" -o "$WORK/ci/$f" "$(api GET "/releases/$RID" | python3 -c '
import json, sys
print(next(a["browser_download_url"] for a in json.load(sys.stdin)["assets"] if a["name"] == sys.argv[1]))
' "$f")"
done
if ! cmp -s "$WORK/ci/manifest" "$WORK/out/manifest"; then
	diff "$WORK/ci/manifest" "$WORK/out/manifest" | sed 's/^/  /' || true
	die "the CI build differs from the local build, the draft stays unsigned"
fi
echo "  ${GREEN}CI and local builds are identical${RESET}"

python3 -c '
import sys
sys.path.insert(0, sys.argv[1])
from banly_release import keys, sshsig
data = open(sys.argv[3], "rb").read()
touch = lambda: print("  touch the YubiKey...", file=sys.stderr, flush=True)
try:
    text = sshsig.sign(keys.signer(sys.argv[2], on_touch=touch), "mariadb-amxx-release", data)
except keys.KeyError_ as e:
    sys.exit(str(e))
open(sys.argv[4], "w").write(text)
' "$RELEASE_TOOLS" "$SIGNER" "$WORK/out/manifest" "$WORK/manifest.sig" || die "signing failed, the draft stays unsigned"
"$HERE/verify.sh" "$WORK/ci/manifest" "$WORK/manifest.sig" "$WORK/ci/$PACKAGE" | sed 's/^/  /'

curl -fsS -o /dev/null -H "Authorization: token $TOKEN" -F "attachment=@$WORK/manifest.sig" \
	"$HOST/api/v1/repos/$REPO/releases/$RID/assets?name=manifest.sig"
api PATCH "/releases/$RID" '{"draft":false}' >/dev/null
echo "${GREEN}released: $HOST/$REPO/releases/tag/$TAG${RESET}"
if [ -r "$GITHUB_TOKEN_FILE" ]; then
	echo "${DIM}publishing $TAG on GitHub${RESET}"
	github_release "$TAG" || echo "  ${YELLOW}GitHub release failed, run: $0 github $TAG${RESET}"
fi
