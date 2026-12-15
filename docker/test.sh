#!/bin/sh
# Builds the extension and runs its .phpt test-suite (make test).
#   docker run --rm -v "$PWD":/src:ro kinetis-eventloop-base:8.5 sh /src/docker/test.sh
# Set KINETIS_EVENTLOOP_NATIVE_BACKEND=poll|select|epoll|kqueue to force a native backend.
set -eu
sh /src/docker/build-ext.sh /src /tmp/kinetis-eventloop-build
cd /tmp/kinetis-eventloop-build
# make test runs PHP with -n and extension_dir=modules/: make the shared
# extensions tests may request via --EXTENSIONS-- loadable from there.
for ext in pcntl posix sockets; do
    if [ -f "$(php-config --extension-dir)/$ext.so" ]; then
        cp "$(php-config --extension-dir)/$ext.so" modules/
    fi
done
NO_INTERACTION=1 REPORT_EXIT_STATUS=1 make test TESTS="${TESTS:--q --show-diff tests}"
