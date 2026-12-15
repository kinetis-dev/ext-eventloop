#!/bin/sh
# Compares the public API (reflection) of the extension with the one of the
# userland revolt/event-loop package. The extension's Kinetis\ names are
# printed under Revolt\ (tests/revolt/api-signature.php); any other
# difference, or a Revolt\ name the extension itself declares, fails.
#   docker run --rm -v "$PWD":/src:ro kinetis-eventloop-base:8.5 sh /src/docker/api-diff.sh
set -eu
REVOLT_REF="${REVOLT_REF:-v1.1.0}"
DIR=/work/revolt-api
rm -rf "$DIR"
git -c advice.detachedHead=false clone -q --depth 1 --branch "$REVOLT_REF" https://github.com/revoltphp/event-loop.git "$DIR"
(cd "$DIR" && composer dump-autoload -q)

# Userland: without the extension (php -n ignores the ini files loading it).
php -n -r '$inspect = "Revolt"; require "'"$DIR"'/vendor/autoload.php"; require "/src/tests/revolt/api-signature.php";' > /tmp/api-userland.txt

sh /src/docker/build-ext.sh >/dev/null
php /src/tests/revolt/api-signature.php Kinetis Revolt > /tmp/api-extension.txt

if diff -u /tmp/api-userland.txt /tmp/api-extension.txt; then
    echo "Public API of the extension (Kinetis\\ mapped to Revolt\\) is identical to revolt/event-loop $REVOLT_REF ($(wc -l < /tmp/api-extension.txt) lines compared)."
else
    echo "Public API of the extension differs from revolt/event-loop $REVOLT_REF (see diff above)." >&2
    exit 1
fi
