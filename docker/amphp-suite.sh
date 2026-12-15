#!/bin/sh
# Runs the PHPUnit suite of an amphp package with the extension loaded and
# revolt/event-loop replaced (so Composer does not install it).
#
#   docker run --rm -v "$PWD":/src:ro kinetis-eventloop-base:8.5 sh /src/docker/amphp-suite.sh amp
#   docker run --rm -v "$PWD":/src:ro kinetis-eventloop-base:8.5 sh /src/docker/amphp-suite.sh byte-stream
#
# The second argument selects the tag (default: latest v3.x for amp, v2.x for byte-stream).
set -eu
PACKAGE="${1:-amp}"
DIR="/work/amphp-$PACKAGE"

case "$PACKAGE" in
    amp) PATTERN='v3.*' ;;
    byte-stream) PATTERN='v2.*' ;;
    *) PATTERN='v*' ;;
esac

sh /src/docker/build-ext.sh >/dev/null

rm -rf "$DIR"
git clone -q "https://github.com/amphp/$PACKAGE.git" "$DIR"
cd "$DIR"
REF="${2:-$(git tag -l "$PATTERN" --sort=-v:refname | grep -v -- '-' | head -1)}"
git -c advice.detachedHead=false checkout -q "$REF"
echo "amphp/$PACKAGE $REF ($(git rev-parse HEAD))"

# What a consuming project gets from kinetis/eventloop-revolt-bridge: the
# Revolt\ names aliased to the extension's Kinetis\ classes, and
# revolt/event-loop replaced.
cp /src/docker/revolt-aliases.php revolt-aliases.php
php -r '
$file = "composer.json";
$json = json_decode(file_get_contents($file), true);
$json["replace"]["revolt/event-loop"] = "*";
$json["autoload"]["files"][] = "revolt-aliases.php";
unset($json["require-dev"]["psalm/phar"], $json["require-dev"]["vimeo/psalm"]);
file_put_contents($file, json_encode($json, JSON_PRETTY_PRINT | JSON_UNESCAPED_SLASHES) . "\n");
'
grep -A2 '"replace"' composer.json
grep -A3 '"files"' composer.json

composer update -q --no-interaction --no-progress

if [ -d vendor/revolt ] || composer show 2>/dev/null | grep -q '^revolt/'; then
    echo "revolt/event-loop was installed although it is replaced" >&2
    exit 1
fi
echo "revolt/event-loop is not installed (replaced by the extension)."
composer show | grep -E '^amphp/' || true

php -r 'require "vendor/autoload.php"; require "/src/tests/revolt/assert-internal.php";'

# amphp/amp's CompositeCancellationTest::testBenchmark can exceed the default
# 128M memory_limit (seen on PHP 8.1, with userland revolt/event-loop as well).
php -d zend.assertions=1 -d assert.exception=1 -d memory_limit="${MEMORY_LIMIT:-1G}" vendor/bin/phpunit
