#!/bin/sh
# Builds and installs the extension from a source directory (default: /src),
# copying it first so the checkout is never polluted with build artifacts.
#   docker/build-ext.sh [source-dir] [build-dir]
set -eu
SRC="${1:-/src}"
BUILD="${2:-/tmp/kinetis-eventloop-build}"
rm -rf "$BUILD"
mkdir -p "$BUILD"
(cd "$SRC" && tar --exclude=.git -cf - .) | (cd "$BUILD" && tar -xf -)
cd "$BUILD"
LOG="$BUILD/build.log"
if ! { phpize && ./configure --enable-kinetis_eventloop && make -j"$(nproc)" && make install; } >"$LOG" 2>&1; then
    cat "$LOG" >&2
    exit 1
fi
docker-php-ext-enable kinetis_eventloop
php -m | grep -x kinetis_eventloop >/dev/null
echo "kinetis_eventloop $(php -r 'echo phpversion("kinetis_eventloop");') built for PHP $(php -r 'echo PHP_VERSION, PHP_ZTS ? " ZTS" : " NTS";') in $BUILD"
