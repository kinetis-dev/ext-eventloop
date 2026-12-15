#!/bin/sh
# Runs revolt/event-loop's own PHPUnit suite with the extension loaded.
#
# Revolt's src/ directory is deleted before running, so no class can come
# from userland: every class the tests use must be provided by the extension,
# under its Revolt\ name through docker/revolt-aliases.php.
# Extra arguments are passed to PHPUnit.
#
#   docker run --rm -v "$PWD":/src:ro kinetis-eventloop-base:8.5 sh /src/docker/revolt-suite.sh
set -eu
REVOLT_REF="${REVOLT_REF:-v1.1.0}"
DIR=/work/revolt-event-loop

sh /src/docker/build-ext.sh

rm -rf "$DIR"
git -c advice.detachedHead=false clone -q --depth 1 --branch "$REVOLT_REF" https://github.com/revoltphp/event-loop.git "$DIR"
cd "$DIR"
echo "revolt/event-loop $(git describe --tags) ($(git rev-parse HEAD))"

rm -rf src
mkdir src
cp /src/tests/revolt/NativeDriverTest.php /src/tests/revolt/TracingNativeDriverTest.php test/Driver/

# The tests use the Revolt\ names: alias them to the extension's Kinetis\
# classes through the suite's autoloader, as kinetis/eventloop-revolt-bridge
# does (it also reaches the .phpt tests PHPUnit runs in child processes).
cp /src/docker/revolt-aliases.php revolt-aliases.php
php -r '
$json = json_decode(file_get_contents("composer.json"), true);
$json["autoload"]["files"][] = "revolt-aliases.php";
file_put_contents("composer.json", json_encode($json, JSON_PRETTY_PRINT | JSON_UNESCAPED_SLASHES) . "\n");
'

# Known gaps, documented in docs/technical.md ("Differences from revolt/event-loop"),
# are excluded so that the suite exits 0 on a correct tree and non-zero on any
# new failure (known failures are handled after the run, see below):
# - TimerQueueTest tests the @internal Kinetis\EventLoop\Internal\TimerQueue and
#   TimerCallback classes, which the extension does not provide.
# - event_loop_destruction_order_io_poll.phpt constructs IoPollDriver whenever
#   PHP has the Io\Poll API (8.6+), without checking isSupported(); the
#   extension never supports IoPollDriver. Below 8.6 the test skips itself.
echo "Excluded known gaps:"
rm test/Driver/TimerQueueTest.php
echo "  - test/Driver/TimerQueueTest.php (Internal\TimerQueue is not provided)"
rm test/event_loop_destruction_order_io_poll.phpt
echo "  - test/event_loop_destruction_order_io_poll.phpt (IoPollDriver is not supported)"

# Only PHPUnit is needed: drop the static analysis tools, which do not
# install on every PHP version.
composer remove -q --dev --no-update --no-interaction psalm/phar jetbrains/phpstorm-stubs
composer update -q --no-interaction --no-progress
php -r 'require "vendor/autoload.php"; require "/src/tests/revolt/assert-internal.php";'

# PHPUnit's verdict is replaced by docker/revolt-suite-check.php, which
# reads the JUnit report: the run passes only if the failures are exactly
# the known ones it lists (testLoopException, whose message names the
# extension's Kinetis\ wrapper; see the comment there), and fails on any
# other failure or error, and on a known test that passes.
status=0
php -d zend.assertions=1 -d assert.exception=1 vendor/bin/phpunit --log-junit /tmp/revolt-suite.junit.xml "$@" || status=$?
exec php /src/docker/revolt-suite-check.php /tmp/revolt-suite.junit.xml "$status"
