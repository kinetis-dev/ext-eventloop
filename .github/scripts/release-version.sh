#!/bin/sh
# Decides whether a build releases: compares PHP_KINETIS_EVENTLOOP_VERSION in
# php_kinetis_eventloop.h with the highest v* tag of the repository (all tags
# must have been fetched), by SemVer 2.0.0 precedence.
#
#   sh .github/scripts/release-version.sh
#
#   higher than the highest tag (or no tag yet) -> release=true
#     ... unless the version ends in "-dev"      -> release=false
#   the same as the highest tag                  -> release=false
#   lower than the highest tag                   -> exits 1
#
# A "-dev" version is lower than the release it leads to (1.1.0-dev < 1.1.0),
# so it must still be higher than the highest tag: after v1.0.0, develop at
# 1.0.1-dev or 1.1.0-dev; after v1.1.0-rc1, at 1.1.0-rc2-dev.
#
# Prints key=value lines (release, version, tag, prerelease, previous) and
# appends them to $GITHUB_OUTPUT when set. With $GITHUB_STEP_SUMMARY set, it
# also summarizes what merging (pull_request) or this push does.
set -eu
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
HEADER="$ROOT/php_kinetis_eventloop.h"
SEMVER='^[0-9]+\.[0-9]+\.[0-9]+(-[0-9A-Za-z.-]+)?$'

# Prints -1, 0 or 1: the SemVer precedence of $1 against $2 (no "v", no build
# metadata). Pre-release identifiers: numeric ones compare numerically and
# sort before alphanumeric ones, which compare in ASCII order; a version
# without pre-release sorts after the same version with one.
semver_cmp() {
    awk -v a="$1" -v b="$2" '
    function cmp_id(x, y,    xn, yn) {
        xn = (x ~ /^[0-9]+$/)
        yn = (y ~ /^[0-9]+$/)
        if (xn && yn) return (x + 0 < y + 0) ? -1 : ((x + 0 > y + 0) ? 1 : 0)
        if (xn) return -1
        if (yn) return 1
        return (x < y) ? -1 : ((x > y) ? 1 : 0)
    }
    BEGIN {
        ia = index(a, "-"); ib = index(b, "-")
        ca = ia ? substr(a, 1, ia - 1) : a; pa = ia ? substr(a, ia + 1) : ""
        cb = ib ? substr(b, 1, ib - 1) : b; pb = ib ? substr(b, ib + 1) : ""
        split(ca, x, "."); split(cb, y, ".")
        for (i = 1; i <= 3; i++) {
            c = cmp_id(x[i], y[i])
            if (c != 0) { print c; exit }
        }
        if (pa == "" && pb == "") { print 0; exit }
        if (pa == "") { print 1; exit }
        if (pb == "") { print -1; exit }
        na = split(pa, p, "."); nb = split(pb, q, ".")
        for (i = 1; i <= na && i <= nb; i++) {
            c = cmp_id(p[i], q[i])
            if (c != 0) { print c; exit }
        }
        print (na < nb) ? -1 : ((na > nb) ? 1 : 0)
    }'
}

version=$(sed -n -E 's/^#[[:space:]]*define[[:space:]]+PHP_KINETIS_EVENTLOOP_VERSION[[:space:]]+"([^"]*)".*/\1/p' "$HEADER")
if [ -z "$version" ]; then
    echo "PHP_KINETIS_EVENTLOOP_VERSION not found in $HEADER" >&2
    exit 1
fi
if ! printf '%s\n' "$version" | grep -Eq "$SEMVER"; then
    echo "PHP_KINETIS_EVENTLOOP_VERSION \"$version\" is not a X.Y.Z[-pre-release] version" >&2
    exit 1
fi

previous=""
for t in $(git -C "$ROOT" tag -l 'v*'); do
    v=${t#v}
    printf '%s\n' "$v" | grep -Eq "$SEMVER" || continue
    if [ -z "$previous" ] || [ "$(semver_cmp "$v" "$previous")" = 1 ]; then
        previous=$v
    fi
done

if [ -z "$previous" ]; then
    order=1
else
    order=$(semver_cmp "$version" "$previous")
fi

if [ "$order" = -1 ]; then
    echo "PHP_KINETIS_EVENTLOOP_VERSION \"$version\" is lower than the highest tag v$previous" >&2
    if [ -n "${GITHUB_STEP_SUMMARY:-}" ]; then
        echo "**Version error:** \`$version\` (php_kinetis_eventloop.h) is lower than the highest tag \`v$previous\`." >> "$GITHUB_STEP_SUMMARY"
    fi
    exit 1
fi

case "$version" in
    *-dev) release=false; why="a -dev version never releases" ;;
    *)
        if [ "$order" = 1 ]; then
            release=true; why="higher than ${previous:+v}${previous:-any tag (none yet)}"
        else
            release=false; why="v$version is already tagged"
        fi
        ;;
esac
case "$version" in
    *-*) prerelease=true ;;
    *) prerelease=false ;;
esac

out="release=$release
version=$version
tag=v$version
prerelease=$prerelease
previous=${previous:+v}$previous"
printf '%s\n' "$out"
if [ -n "${GITHUB_OUTPUT:-}" ]; then
    printf '%s\n' "$out" >> "$GITHUB_OUTPUT"
fi

if [ -n "${GITHUB_STEP_SUMMARY:-}" ]; then
    if [ "${GITHUB_EVENT_NAME:-}" = pull_request ]; then
        when="Merging this pull request into main"
    else
        when="This run"
    fi
    if [ "$release" = true ]; then
        kind="release"
        [ "$prerelease" = true ] && kind="pre-release"
        echo "### $when will release v$version" >> "$GITHUB_STEP_SUMMARY"
        echo "It tags \`v$version\` and publishes the GitHub $kind with the 30 pre-built binaries ($why)." >> "$GITHUB_STEP_SUMMARY"
        echo "::notice title=Release::$when will release v$version"
    else
        echo "### $when will not release" >> "$GITHUB_STEP_SUMMARY"
        echo "Version \`$version\` in php_kinetis_eventloop.h: $why. Bump it to a higher X.Y.Z (without -dev) to release." >> "$GITHUB_STEP_SUMMARY"
    fi
fi
