#!/bin/sh
# Builds, tests and packages one Linux pre-built binary. Runs inside an
# official php image, Debian (glibc) or Alpine (musl), with the checkout
# mounted read-only at /src:
#
#   docker run --rm -v "$PWD":/src:ro -v "$PWD/dist":/dist php:8.5-cli-bookworm \
#       sh /src/.github/scripts/build-linux-binary.sh v1.0.0 /dist
#
# The .phpt tests (docker/test.sh) run against the build before
# package-binary.sh zips it and checks the name with PIE.
set -eu
TAG="${1:?usage: build-linux-binary.sh <tag> <out-dir>}"
OUT="${2:?usage: build-linux-binary.sh <tag> <out-dir>}"

if command -v apk >/dev/null 2>&1; then
    # install-base.sh is Debian-only. Alpine's PHP has posix built in.
    # shellcheck disable=SC2086
    apk add --no-cache $PHPIZE_DEPS linux-headers curl zip unzip >/dev/null
    docker-php-ext-install -j"$(nproc)" pcntl sockets >/dev/null
else
    sh /src/docker/install-base.sh >/dev/null
    apt-get update -qq
    apt-get install -y -qq --no-install-recommends zip >/dev/null
    rm -rf /var/lib/apt/lists/*
fi

sh /src/docker/test.sh
sh /src/.github/scripts/package-binary.sh /tmp/kinetis-eventloop-build/modules/kinetis_eventloop.so "$TAG" "$OUT"
