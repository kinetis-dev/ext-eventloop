#!/bin/sh
# Builds the extension against a native (non-Docker) PHP and runs one check,
# the way the docker/*.sh scripts do on Linux. Intended for macOS, where the
# kqueue backend is the default; works on any POSIX host. CI (ci.yml) runs
# its phpt check on the macOS runners before packaging each binary.
#
#   sh scripts/macos-test.sh <php-prefix> <check> [phpunit arguments...]
#
# <php-prefix> contains bin/php, bin/phpize and bin/php-config.
# <check> is one of:
#   phpt          the extension's .phpt tests (make test; TESTS= overrides)
#   revolt-suite  revolt/event-loop's PHPUnit suite, src/ deleted, known gaps excluded
#   amp           amphp/amp v3 PHPUnit suite, revolt/event-loop replaced
#   byte-stream   amphp/byte-stream v2 PHPUnit suite, revolt/event-loop replaced
#   api-diff      public API (reflection) compared with revolt/event-loop
#
# KINETIS_EVENTLOOP_NATIVE_BACKEND=kqueue|poll|select forces the native backend.
# WORK (default: $TMPDIR/kinetis-eventloop-macos) holds the build, the suite checkouts
# and Composer's home; COMPOSER_PHAR points to composer.phar (downloaded to
# $WORK if unset), and COMPOSER_UPDATE_ARGS is passed to `composer update`
# (e.g. --prefer-source where dist downloads fail). The checkout itself is
# never written to.
# Single-quoted PHP code is passed to php -r on purpose.
# shellcheck disable=SC2016
set -eu

PREFIX="${1:?usage: macos-test.sh <php-prefix> <check> [args...]}"
CHECK="${2:?usage: macos-test.sh <php-prefix> <check> [args...]}"
shift 2

SRC="$(cd "$(dirname "$0")/.." && pwd)"
PHP="$PREFIX/bin/php"
WORK="${WORK:-${TMPDIR:-/tmp}/kinetis-eventloop-macos}"
TAG="$("$PHP" -r 'echo PHP_VERSION, PHP_ZTS ? "-zts" : "", PHP_DEBUG ? "-debug" : "";')"
BUILD="$WORK/build-$TAG"
REVOLT_REF="${REVOLT_REF:-v1.1.0}"
export COMPOSER_HOME="${COMPOSER_HOME:-$WORK/composer-home}"
export COMPOSER_ALLOW_SUPERUSER=1

mkdir -p "$WORK"

# {{{ Build (a copy of the tree, so the checkout is never polluted)
rm -rf "$BUILD"
mkdir -p "$BUILD"
(cd "$SRC" && tar --exclude=.git --exclude=./tmp -cf - .) | (cd "$BUILD" && tar -xf -)
build_phpize() {
    "$PREFIX/bin/phpize" && ./configure --enable-kinetis_eventloop --with-php-config="$PREFIX/bin/php-config" \
        && make -j"$(sysctl -n hw.ncpu 2>/dev/null || nproc)"
}

# Without autoconf (phpize needs it): compile with the flags phpize would use
# and the macros config.m4 defines, from the same link probes
# (EVENTLOOP_PROBE_BACKEND).
build_direct() {
    defs="-DCOMPILE_DL_KINETIS_EVENTLOOP=1 -DZEND_ENABLE_STATIC_TSRMLS_CACHE=1 -DHAVE_KINETIS_EVENTLOOP=1"
    sources="kinetis_eventloop.c eventloop_driver.c eventloop_suspension.c eventloop_timer.c eventloop_native.c eventloop_stream_select.c eventloop_tracing.c"
    probe() { # name macro; the probe program on stdin
        if ${CC:-cc} -x c -o "$BUILD/probe-$1" - >/dev/null 2>&1; then
            defs="$defs -D$2=1"
            sources="$sources backend_$1.c"
        fi
        rm -f "$BUILD/probe-$1"
    }
    probe epoll EVENTLOOP_HAVE_EPOLL <<'C'
#include <sys/epoll.h>
int main(void)
{
  struct epoll_event ev = {0};
  int fd = epoll_create1(EPOLL_CLOEXEC);

  ev.events = EPOLLIN | EPOLLOUT | EPOLLRDHUP;
  return epoll_ctl(fd, EPOLL_CTL_ADD, 0, &ev) | epoll_wait(fd, &ev, 1, 0);
}
C
    probe kqueue EVENTLOOP_HAVE_KQUEUE <<'C'
#include <stddef.h>
#include <sys/types.h>
#include <sys/event.h>
#include <sys/time.h>
int main(void)
{
  struct kevent change, result;
  struct timespec zero = {0, 0};
  int kq = kqueue();

  EV_SET(&change, 0, EVFILT_READ, EV_ADD | EV_RECEIPT, 0, 0, NULL);
  return kevent(kq, &change, 1, &result, 1, &zero);
}
C
    probe poll EVENTLOOP_HAVE_POLL <<'C'
#include <poll.h>
int main(void)
{
  struct pollfd pfd;

  pfd.fd = 0;
  pfd.events = POLLIN | POLLOUT;
  pfd.revents = 0;
  return poll(&pfd, (nfds_t)1, 0);
}
C
    sources="$sources backend_select.c"
    mkdir -p modules
    echo "direct build: $defs"
    # shellcheck disable=SC2086,SC2046
    ${CC:-cc} -O2 -g -Wall -fPIC -shared -undefined dynamic_lookup $defs -I. \
        $("$PREFIX/bin/php-config" --includes) -o modules/kinetis_eventloop.so $sources
}

if command -v "${PHP_AUTOCONF:-autoconf}" >/dev/null 2>&1; then
    BUILD_KIND=phpize
else
    BUILD_KIND=direct
fi
if ! (cd "$BUILD" && "build_$BUILD_KIND") >"$BUILD/build.log" 2>&1; then
    cat "$BUILD/build.log" >&2
    exit 1
fi
SO="$BUILD/modules/kinetis_eventloop.so"

# Loaded through a scan directory, so that the PHP processes PHPUnit starts
# for .phpt tests load it as well.
mkdir -p "$BUILD/conf.d"
echo "extension=$SO" > "$BUILD/conf.d/kinetis_eventloop.ini"
with_ext() {
    PHP_INI_SCAN_DIR="$BUILD/conf.d" "$PHP" "$@"
}
echo "kinetis_eventloop $(with_ext -r 'echo phpversion("kinetis_eventloop");') built ($BUILD_KIND) for PHP $TAG, backend $(with_ext -r 'echo Kinetis\EventLoop::getDriver()->getBackend();')"
# }}}

composer() {
    if [ -z "${COMPOSER_PHAR:-}" ]; then
        COMPOSER_PHAR="$WORK/composer.phar"
        [ -f "$COMPOSER_PHAR" ] || curl -fsSL -o "$COMPOSER_PHAR" https://getcomposer.org/download/latest-stable/composer.phar
    fi
    "$PHP" "$COMPOSER_PHAR" "$@"
}

clone() { # url ref dir
    rm -rf "$3"
    git -c advice.detachedHead=false clone -q --depth 1 --branch "$2" "$1" "$3"
}

case "$CHECK" in
    phpt)
        # As `make test` runs it, which a direct build has no Makefile for.
        cd "$BUILD"
        # Tests run with -n and extension_dir=modules/: make the shared
        # extensions they may request via --EXTENSIONS-- loadable from there,
        # as docker/test.sh does.
        ext_dir="$("$PREFIX/bin/php-config" --extension-dir)"
        for ext in pcntl posix sockets; do
            if [ -f "$ext_dir/$ext.so" ]; then
                cp "$ext_dir/$ext.so" modules/
            fi
        done
        # Packaged PHPs (Homebrew, Debian) may not ship lib/php/build; phpize
        # copies run-tests.php into the build directory.
        RUN_TESTS="$PREFIX/lib/php/build/run-tests.php"
        [ -f "$RUN_TESTS" ] || RUN_TESTS="$BUILD/run-tests.php"
        # shellcheck disable=SC2086
        NO_INTERACTION=1 REPORT_EXIT_STATUS=1 "$PHP" -n "$RUN_TESTS" -n -p "$PHP" \
            -d extension_dir="$BUILD/modules" -d extension=kinetis_eventloop.so ${TESTS:--q --show-diff tests}
        ;;

    revolt-suite)
        DIR="$WORK/revolt-event-loop-$TAG"
        clone https://github.com/revoltphp/event-loop.git "$REVOLT_REF" "$DIR"
        cd "$DIR"
        echo "revolt/event-loop $REVOLT_REF ($(git rev-parse HEAD))"
        rm -rf src
        mkdir src
        cp "$SRC/tests/revolt/NativeDriverTest.php" "$SRC/tests/revolt/TracingNativeDriverTest.php" test/Driver/
        # Revolt\ names through the aliases, as in docker/revolt-suite.sh.
        cp "$SRC/docker/revolt-aliases.php" revolt-aliases.php
        "$PHP" -r '
            $json = json_decode(file_get_contents("composer.json"), true);
            $json["autoload"]["files"][] = "revolt-aliases.php";
            file_put_contents("composer.json", json_encode($json, JSON_PRETTY_PRINT | JSON_UNESCAPED_SLASHES) . "\n");
        '
        # Known gaps, as in docker/revolt-suite.sh.
        rm test/Driver/TimerQueueTest.php test/event_loop_destruction_order_io_poll.phpt
        echo "Excluded known gaps: test/Driver/TimerQueueTest.php, test/event_loop_destruction_order_io_poll.phpt"
        composer remove -q --dev --no-update --no-interaction psalm/phar jetbrains/phpstorm-stubs
        # shellcheck disable=SC2086
        composer update -q --no-interaction --no-progress ${COMPOSER_UPDATE_ARGS:-}
        with_ext -r 'require "vendor/autoload.php"; require "'"$SRC"'/tests/revolt/assert-internal.php";'
        # Known failures are accepted as in docker/revolt-suite.sh.
        status=0
        with_ext -d zend.assertions=1 -d assert.exception=1 vendor/bin/phpunit --log-junit "$DIR/junit.xml" "$@" || status=$?
        "$PHP" -n "$SRC/docker/revolt-suite-check.php" "$DIR/junit.xml" "$status"
        ;;

    amp | byte-stream)
        case "$CHECK" in
            amp) PATTERN='v3.*' ;;
            byte-stream) PATTERN='v2.*' ;;
        esac
        DIR="$WORK/amphp-$CHECK-$TAG"
        rm -rf "$DIR"
        git clone -q "https://github.com/amphp/$CHECK.git" "$DIR"
        cd "$DIR"
        REF="${AMPHP_REF:-$(git tag -l "$PATTERN" --sort=-v:refname | grep -v -- '-' | head -1)}"
        git -c advice.detachedHead=false checkout -q "$REF"
        echo "amphp/$CHECK $REF ($(git rev-parse HEAD))"
        cp "$SRC/docker/revolt-aliases.php" revolt-aliases.php
        "$PHP" -r '
            $json = json_decode(file_get_contents("composer.json"), true);
            $json["replace"]["revolt/event-loop"] = "*";
            $json["autoload"]["files"][] = "revolt-aliases.php";
            unset($json["require-dev"]["psalm/phar"], $json["require-dev"]["vimeo/psalm"]);
            file_put_contents("composer.json", json_encode($json, JSON_PRETTY_PRINT | JSON_UNESCAPED_SLASHES) . "\n");
        '
        # shellcheck disable=SC2086
        composer update -q --no-interaction --no-progress ${COMPOSER_UPDATE_ARGS:-}
        if [ -d vendor/revolt ]; then
            echo "revolt/event-loop was installed although it is replaced" >&2
            exit 1
        fi
        with_ext -r 'require "vendor/autoload.php"; require "'"$SRC"'/tests/revolt/assert-internal.php";'
        with_ext -d zend.assertions=1 -d assert.exception=1 -d memory_limit="${MEMORY_LIMIT:-1G}" vendor/bin/phpunit "$@"
        ;;

    api-diff)
        DIR="$WORK/revolt-api-$TAG"
        clone https://github.com/revoltphp/event-loop.git "$REVOLT_REF" "$DIR"
        (cd "$DIR" && composer dump-autoload -q)
        "$PHP" -n -r '$inspect = "Revolt"; require "'"$DIR"'/vendor/autoload.php"; require "'"$SRC"'/tests/revolt/api-signature.php";' > "$WORK/api-userland-$TAG.txt"
        with_ext "$SRC/tests/revolt/api-signature.php" Kinetis Revolt > "$WORK/api-extension-$TAG.txt"
        if diff -u "$WORK/api-userland-$TAG.txt" "$WORK/api-extension-$TAG.txt"; then
            echo "Public API of the extension (Kinetis\\ mapped to Revolt\\) is identical to revolt/event-loop $REVOLT_REF ($(wc -l < "$WORK/api-extension-$TAG.txt" | tr -d ' ') lines compared)."
        else
            echo "Public API of the extension differs from revolt/event-loop $REVOLT_REF (see diff above)." >&2
            exit 1
        fi
        ;;

    *)
        echo "unknown check: $CHECK" >&2
        exit 2
        ;;
esac
