# kinetis/ext-eventloop technical notes

This document holds what the [README](../README.md) leaves out: how the extension maps onto revolt/event-loop in detail, why it needs PHP 8.4, the requirements and every way to install it, how the pre-built binaries are made and named, the drivers and how the native backend is chosen, every known difference from revolt/event-loop, how to run the tests, how the extension is verified and with what results, and how CI tests and releases it.

## Revolt compatibility

The classes are revolt/event-loop's, one to one, with `Kinetis\` in place of `Revolt\` (`Revolt\EventLoop` is `Kinetis\EventLoop`, `Revolt\EventLoop\Driver` is `Kinetis\EventLoop\Driver`, and so on). The bridge package [`kinetis/eventloop-revolt-bridge`](https://github.com/kinetis-dev/eventloop-revolt-bridge) restores the `Revolt\` names: it aliases each `Revolt\` class to its `Kinetis\` class with `class_alias()` when Composer's autoloader loads, so `instanceof`, `catch` and type declarations see the same classes, and it declares `replace: revolt/event-loop`, so that Composer does not install the userland package. Code written against Revolt, including [amphp](https://amphp.org) v3, then runs unchanged. The test suites of revolt/event-loop and amphp run here the same way, through the test-only `docker/revolt-aliases.php`.

## PHP version

The extension needs PHP >= 8.4 (NTS or ZTS) and is tested on 8.4, 8.5 and 8.6: it switches fibers through engine functions (`zend_fiber_start()`, `zend_fiber_resume()`, `zend_fiber_suspend()`) that PHP exports from 8.4 on. The build fails on older versions. (revolt/event-loop itself supports PHP 8.1+.)

## Installation

Requirements:

- PHP >= 8.4 (NTS or ZTS), tested on 8.4, 8.5 and 8.6. The build fails on older versions ([why](#php-version)).
- A POSIX-compatible OS. Linux (epoll) and macOS (kqueue) are tested, with every native backend; other systems with kqueue or poll (FreeBSD, …) should work but are untested. `config.w32` is kept, but Windows builds are untested.
- Optional: `ext-pcntl` for `StreamSelectDriver::onSignal()` (`NativeDriver` handles signals itself).

### With PIE

PIE 1.4.0 or newer is required.

```sh
pie install kinetis/ext-eventloop
```

This installs the latest tagged release. To install the development branch before a release, add the Git repository first:

```sh
pie repository:add vcs https://github.com/kinetis-dev/ext-eventloop
pie install 'kinetis/ext-eventloop:*@dev'
```

PIE installs the extension and enables it with `extension=kinetis_eventloop`. Check it:

```sh
php -m | grep -x kinetis_eventloop
php -r 'var_dump((new ReflectionClass(Kinetis\EventLoop::class))->isInternal());'   # bool(true)
```

PIE downloads a [pre-built binary](#pre-built-binaries) when one matches your PHP, and builds from source otherwise.

### From source

```sh
phpize
./configure --enable-kinetis_eventloop
make
make test
sudo make install
```

```ini
; php.ini or conf.d/kinetis_eventloop.ini
extension=kinetis_eventloop
```

### Docker

```sh
docker build -f docker/Dockerfile --target ext --build-arg PHP_IMAGE=php:8.5-cli -t kinetis-eventloop .
docker run --rm kinetis-eventloop php -m
```

## Pre-built binaries

`pie install kinetis/ext-eventloop` installs the latest tagged release. PIE 1.4.0 or newer is required: `composer.json` sets `"download-url-method": ["pre-packaged-binary", "composer-default"]`, which older PIE versions cannot read.

Each `v*` release has pre-built binaries attached, for PHP 8.4, 8.5 and 8.6, NTS and ZTS, on:

- Linux x86_64 and arm64, glibc (built on Debian bookworm; every glibc binary needs glibc 2.34 or newer, e.g. Debian 12, Ubuntu 22.04, RHEL 9) and musl (Alpine)
- macOS arm64

PIE downloads the binary matching your PHP and skips the build: no `phpize` or compiler is needed. PIE builds from source instead when no binary matches (other platforms, debug PHP builds), when configure options are passed to `pie install`, and for `pie build`. The assets are named the way PIE looks for them, e.g. `php_kinetis_eventloop-v1.0.0_php8.5-x86_64-linux-glibc.zip` or `php_kinetis_eventloop-v1.0.0_php8.5-arm64-darwin-bsdlibc-zts.zip`. Each zip holds `kinetis_eventloop.so`, and `SHA256SUMS` lists their checksums. How CI builds, tests and publishes them is in [CI and releases](#ci-and-releases).

## Drivers

`EventLoop::getDriver()` returns a `Kinetis\EventLoop\Driver` object. `DriverFactory` (used by `getDriver()`) creates the native driver unless the `KINETIS_EVENTLOOP_DRIVER` environment variable names another class, and wraps the driver in a `TracingDriver` when `KINETIS_EVENTLOOP_DRIVER_DEBUG_TRACE` is set, as in Revolt.

- **`Kinetis\EventLoop\Driver\NativeDriver`**: extension only, the default driver. Watches streams with epoll, kqueue, poll or select (best available), handles signals with `sigaction()`. `getBackend()` returns the backend name; `getHandle()` returns `null`.
- **`Kinetis\EventLoop\Driver\StreamSelectDriver`**: port of Revolt's driver. Uses PHP's `stream_select()`, so stream buffers are taken into account; signals need ext-pcntl.
- **`Kinetis\EventLoop\Driver\TracingDriver`**: port of Revolt's debugging decorator (`dump()`, creation and cancellation traces).
- **`EvDriver`, `EventDriver`, `UvDriver`, `IoPollDriver`**: declared for compatibility. `isSupported()` returns `false` and constructing them throws.

Any userland class implementing `Kinetis\EventLoop\Driver` can be passed to `EventLoop::setDriver()`, and the facade then delegates every call to it, with Revolt's rules (no swapping while the driver runs; garbage is collected with a throwing temporary driver).

The native backend is chosen in this order: epoll > kqueue > poll > select. Set `KINETIS_EVENTLOOP_NATIVE_BACKEND=epoll|kqueue|poll|select` to force one (an extension-specific knob, mostly for testing). Regular files and descriptors the backend refuses (such as `/dev/null` with epoll, or with macOS `poll()`, which answers `POLLNVAL` for it) are reported as always ready, as `stream_select()` does.

## Differences from revolt/event-loop

The public API (classes, methods, parameter names, types, defaults, constants, finality) is identical to revolt/event-loop v1.1.0, with `Kinetis\` in place of `Revolt\`. `tests/038_api_signature.phpt` checks it through reflection, and `docker/api-diff.sh` diffs it against the userland package with the `Kinetis\` prefix mapped to `Revolt\`. The known differences are:

- **`Kinetis\EventLoop\Internal\*`** is `@internal` in Revolt and differs here:
  - `Internal\AbstractDriver` exists, so `instanceof` and `get_parent_class()` behave the same, but it cannot be extended in userland.
  - Its protected hooks (`activate()`, `dispatch()`, `deactivate()`, `now()`, `enqueueCallback()`, `error()`) do not exist.
  - `DriverCallback` and its subclasses, `TimerQueue` and `ClosureHelper` do not exist. Revolt's own `TimerQueueTest` tests them directly, so `docker/revolt-suite.sh` removes it. Exposing them would mean exposing callback objects the native engine does not use.
  - `Internal\CallbackFiber` is an extra internal class: the fiber bodies (callbacks, the error handler) and the extension's helper callables are its private methods, so Revolt's classes show no extension-only private methods through reflection, except `DriverSuspension::resumeFiber()` and `throwIntoFiber()`, which name the callback in `UncaughtThrowable` messages (`tests/073_reflection_private_helpers.phpt`). Revolt's private properties and methods do not exist.
- **`EvDriver`, `EventDriver`, `UvDriver` and `IoPollDriver`** are never supported, even if ext-ev, ext-event or ext-uv is loaded.
- **Static constructors** of `InvalidCallbackError` and `UncaughtThrowable` declare their own class name as return type instead of `self`. `gen_stub.php` requires the class name; the resulting type is the same.
- **`NaN` delays and intervals are rejected** with Revolt's "must be greater than or equal to zero" error, because they would corrupt the timer queue. Revolt accepts them. Infinite and huge values are accepted, as in Revolt.
- **Callback descriptions** in `UncaughtThrowable` and `InvalidCallbackError` messages name internal callables without a file and line, e.g. `Kinetis\EventLoop\Internal\DriverSuspension::resumeFiber`, and name the `Kinetis\` classes, also through the `Revolt\` aliases. revolt/event-loop's `DriverTest::testLoopException` expects the description of a `TracingDriver` callback to start with `Revolt\EventLoop` and gets `Kinetis\EventLoop\Internal\CallbackFiber::invokeWrapped` (`tests/077_uncaught_callback_message.phpt` pins the message). Its two runs, in `TracingDriverTest` and `TracingNativeDriverTest`, are expected failures: `docker/revolt-suite-check.php` accepts exactly these, with this message, and the suite exits 0; any other failure, or one of them passing, fails it.
- **Stack traces** of code running in loop callbacks and in fibers resumed by a suspension have no `Fiber->start()`, `Fiber->resume()`, `DriverSuspension::resumeFiber()` or loop fiber frames between the fiber's frames and the extension's internal frames (`CallbackFiber->run()`, then the `run()` or `suspend()` call that runs the loop): the extension switches fibers through the engine directly. The number of frames is the same for every resumed fiber, as Revolt's tests require. An error handler runs below `CallbackFiber->runErrorHandler()` and a `defer()` or `delay()` callback of a `TracingDriver` below `CallbackFiber->invokeWrapped()`, where Revolt has closures of `AbstractDriver` and `TracingDriver`.
- **No loop fiber.** Revolt runs its loop in a dedicated fiber that `{main}` resumes; the extension runs it in place, on `{main}`'s stack, and returns to `{main}` where Revolt's loop fiber would suspend. Callbacks and microtasks still run in the callback fiber, so they see the same fibers. Only code the loop itself runs outside of callbacks differs: destructors of values the loop releases (a value a callback passes to `Fiber::suspend()`, a cancelled callback's closure) and destructors the automatic cycle collector runs during such releases. That code runs on `{main}`'s stack: `Fiber::getCurrent()` is null there, `FiberLocal` gives `{main}`'s values, `EventLoop::run()` and `{main}`'s `Suspension::suspend()` throw "The event loop is already running", and `{main}`'s suspension stays usable afterwards (`tests/065_destructor_on_loop_stack.phpt`). In Revolt that code runs in the loop fiber.
- **`NativeDriver` polls file descriptors**, like Revolt's ev, event and uv drivers: data already buffered inside a PHP stream does not make it readable. amphp disables stream read buffers, and `StreamSelectDriver` has `stream_select()`'s behavior if needed.
- **Forked children** (`pcntl_fork()`) can keep using the loop they inherited, with every backend: in the child, an epoll instance (shared with the parent) or a kqueue (not inherited) is replaced by the child's own, and its streams and signals are registered again; the child also gets its own signal pipe, so that a signal raised in one process cannot wake, or be drained by, the other (`tests/069_fork_child_loop.phpt`, `tests/072_fork_child_signal_pipe.phpt`). Revolt's userland drivers have no kernel state to recreate. This uses a `pthread_atfork()` handler, for which the extension's library is kept loaded once PHP unloads it.
- **Signals** are handled process-wide by `NativeDriver`. If several driver instances watch the same signal, the first one to dispatch consumes it. The handler that was installed before is restored once no watcher is left.
- **Callback fibers are reused.** Revolt 1.1.0 ends a callback fiber that a callback or microtask suspended (e.g. amphp's `async()` awaiting) once that callback returns, and creates a new `Fiber` whenever the callback fiber is lost. The extension keeps such a fiber and makes it the next callback fiber instead, but only when nothing can observe it: no reference from PHP code to the fiber, its context or its closure, no weak reference to any of them, and an unchanged `fiber.stack_size`; otherwise it ends as in Revolt. PHP code cannot tell a reused fiber from a fresh one (`tests/076_callback_fiber_reuse.phpt`). Extensions that watch fibers (debuggers, profilers, `zend_fiber_init_context` hooks) see far fewer fibers created, and `spl_object_id()` numbering of later objects can differ, since no new `Fiber` object is allocated. Up to 64 parked fibers per driver, with their C and VM stacks, stay alive until the driver is freed.
- **Microtask arguments** passed to *internal* callables (e.g. `$fiber->start(...)`) are released when the call returns. Userland callables receive them the way Revolt passes them, so an argument a callee drops is released immediately.

## Performance

A benchmark compared two builds of the same Kinetis application, an amphp HTTP server, that differ only in the event loop:

- **A, `kinetis-amphp`:** userland revolt/event-loop with `Revolt\EventLoop\Driver\EventDriver` (ext-event 4.0.2; libevent uses epoll).
- **B, `kinetis-amphp-eventloop`:** `kinetis_eventloop` 1.0.0-dev (commit `b3f20a0`) with `Kinetis\EventLoop\Driver\NativeDriver` (epoll), and the [Revolt bridge](https://github.com/kinetis-dev/eventloop-revolt-bridge) replacing revolt/event-loop.

Both builds share:

- the image `php:8.6.0-nts-trixie`, with the same PHP modules (B adds `kinetis_eventloop`);
- the same ini: JIT tracing, a 64M JIT buffer, `memory_limit` 512M;
- the same `composer.lock`, except that B has no revolt/event-loop; the other 40 packages are at identical versions.

### How it was tested

- **Tests:** TechEmpower-style json, plaintext, db, fortunes, queries and updates, on MySQL.
- **Host:** Docker (OrbStack) on aarch64 with 18 CPUs. The application container is limited to 2 CPUs and 2 GB. The application, MySQL and the `wrk` load generator each run in their own container.
- **Sweep:** concurrency 16, 32, 64, 128 and 256, and 1, 5, 10, 15 and 20 queries for the queries and updates tests: 30 measured points per build.
- **Runs:** each point runs for 30 s after a 10 s warm-up, with the latency ramp off (`RAMP=0`). There were 4 full rounds, alternating the order of A and B to cancel out ordering effects.
- **Validation:** every response was validated in every round, and all passed.

### Results

Throughput (requests/s) of B relative to A, per round:

- R1 (B then A): 1.142
- R2 (A then B): 1.134
- R3 (B then A): 1.149
- R4 (A then B): 1.127
- **Overall: about 1.138**

B was faster at all 120 point comparisons (30 points × 4 rounds), by 1.05× to 1.31×. Per test:

- **json:** +7-8%
- **plaintext:** +6-8%
- **db:** +17-22%
- **fortunes:** +17-18%
- **queries:** +10-15% (1 query: 1.21-1.22×)
- **updates:** +16-22% (1 query: 1.25-1.28×)

Other measurements:

- **Latency:** B's p99 is 0.898× A's (median p99 8.7 ms against 10.6 ms).
- **CPU:** about equal; both use about 165% of their 2 CPUs.
- **Memory:** B uses 1.3% less.
- **Noise:** the round-to-round spread had a median of 1.4-1.9% and a maximum of 6.8-9.9%.

The results come from one machine (arm64, in containers), so they are not absolute throughput figures. The meaningful number is the ratio between the two builds.

## Testing

```sh
phpize && ./configure --enable-kinetis_eventloop && make && make test   # local toolchain
docker run --rm -v "$PWD":/src:ro kinetis-eventloop-base:8.5 sh /src/docker/test.sh   # Docker
```

[Verification](#verification) describes the Docker base images, the Compose service for each check, the revolt/event-loop and amphp suites and the results on Linux and macOS; [CI and releases](#ci-and-releases) describes what CI runs.

## Verification

### The Docker and Compose harness

Everything runs in Docker. The base images are created with `docker/install-base.sh` (`docker/Dockerfile`, target `base`; target `debug` for the debug PHP build; `compose.yaml` has a service per check, including `test-debug`, `test-poll`, `test-select`, `revolt-suite-debug`, `revolt-suite-poll` and `revolt-suite-select`). The Compose services select the PHP with `KINETIS_EVENTLOOP_PHP_IMAGE` / `KINETIS_EVENTLOOP_IMAGE_TAG`, as CI does ([CI and releases](#ci-and-releases)).

`sh docker/verify-all.sh` runs the [Linux checks](#linux-results) (all but the valgrind one) with `docker run` on the base images and prints a summary. The revolt/event-loop harness (`docker/revolt-suite.sh`) excludes exactly the known gaps and prints the excluded list: `TimerQueueTest` and `event_loop_destruction_order_io_poll.phpt` (which constructs `IoPollDriver` once PHP has the `Io\Poll` API, from 8.6 on) are removed. PHPUnit's verdict then goes through `docker/revolt-suite-check.php`, which reads its JUnit report and accepts only the expected `testLoopException` failures; any other failure or error, a crash, or an expected failure that passes makes the suite exit non-zero. `php:8.6-cli` is ZTS, so the 8.6 NTS and debug images start from `php:8.6-nts`, and 8.6 ZTS from `php:8.6-zts`. `docker/api-diff.sh` exits non-zero on any API difference. The amphp suites run with `memory_limit=1G`: amphp/amp's `CompositeCancellationTest::testBenchmark` can exceed the default 128M (seen on PHP 8.1, with userland revolt/event-loop as well).

Run each one with e.g. `docker run --rm -v "$PWD":/src:ro kinetis-eventloop-base:8.5 sh /src/docker/revolt-suite.sh`, or `docker compose run --rm revolt-suite`. The Revolt suite also runs Revolt's generic `DriverTest` against `NativeDriver` and `TracingDriver(NativeDriver)` (`tests/revolt/`), and `tests/revolt/assert-internal.php` fails if any Revolt class is not provided by the extension.

### Linux results

The results below come from commit-time runs on linux/arm64. Not re-run since the `Kinetis\` rename: the revolt/event-loop suite on PHP 8.5 ZTS and 8.4 debug, the amphp suites, api-diff and PIE on PHP 8.5 ZTS and on the debug PHPs.

- **Extension tests (53 `.phpt`)**
  - PHP: 8.4, 8.5, 8.5 ZTS, 8.5 debug, 8.6, 8.6 ZTS, 8.6 debug.
  - Command: `docker compose run --rm test` (and `test-8.4`, `test-zts`, `test-debug`, `test-8.6`, `test-8.6-zts`, `test-8.6-debug`).
  - Result: 53/53 pass on each (no leaks reported on debug).
- **Extension tests, native backends poll and select**
  - PHP: 8.5.
  - Command: `docker compose run --rm test-poll`, `test-select`.
  - Result: 53/53 pass each.
- **Extension tests under valgrind** (`USE_ZEND_ALLOC=0`, `VALGRIND_OPTS=--max-stackframe=131072`, `run-tests.php -m -d pcre.jit=0`)
  - PHP: 8.5 debug, 8.6 debug.
  - Command: none; valgrind 3.24 is installed in the container at run time.
  - Result: no valgrind errors in any of the 53 tests; 51/53 pass on each, the 2 others time 1 ms timers (061) or rely on `memory_limit` (064), which valgrind's slowdown and `USE_ZEND_ALLOC=0` defeat. The PHP images are built without `--with-valgrind`, so fiber stacks are not registered with valgrind; without `--max-stackframe`, valgrind takes a switch between two nearby fiber stacks (`076_callback_fiber_reuse.phpt`) for a stack frame and reports errors inside `zend_fiber_switch_context`.
- **Public API vs revolt/event-loop v1.1.0**
  - PHP: 8.4, 8.5, 8.6, 8.6 ZTS.
  - Command: `docker compose run --rm api-diff`.
  - Result: identical (138 lines, `Kinetis\` mapped to `Revolt\`).
- **revolt/event-loop v1.1.0 PHPUnit suite** (`src/` deleted, known gaps excluded)
  - PHP: 8.4, 8.5, 8.5 debug, 8.6, 8.6 ZTS, 8.6 debug.
  - Command: `docker compose run --rm revolt-suite` (`revolt-suite-debug` on debug).
  - Result: exits 0 on each: 768 tests, 307 skipped (all ev/event/uv/io-poll driver tests), 2 expected failures (`testLoopException`, see [Differences](#differences-from-revoltevent-loop)).
- **revolt/event-loop suite, native backends poll and select**
  - PHP: 8.5.
  - Command: `docker compose run --rm revolt-suite-poll`, `revolt-suite-select` (`--filter 'NativeDriverTest|EventLoopTest|FiberLocalTest'`).
  - Result: exits 0 each: 219 tests, 1 expected failure (`TracingNativeDriverTest::testLoopException`).
- **amphp/amp v3.1.3**, revolt/event-loop replaced
  - PHP: 8.4, 8.5, 8.6, 8.6 ZTS.
  - Command: `docker compose run --rm amp`.
  - Result: OK (96 tests) on each.
- **amphp/byte-stream v2.1.4**, revolt/event-loop replaced
  - PHP: 8.4, 8.5, 8.6, 8.6 ZTS.
  - Command: `docker compose run --rm byte-stream`.
  - Result: OK (148 tests, 1 skipped, as with userland Revolt) on each.
- **PIE install from this checkout**
  - PHP: 8.4, 8.5, 8.6, 8.6 ZTS.
  - Command: `docker compose run --rm pie`.
  - Result: installed and enabled, `Kinetis\EventLoop` internal.

### macOS

`sh scripts/macos-test.sh <php-prefix> <check>` builds the extension against a native PHP (with `phpize`, or with the same flags without autoconf) and runs one check: `phpt`, `revolt-suite`, `amp`, `byte-stream` or `api-diff`, as the `docker/*.sh` scripts do. `KINETIS_EVENTLOOP_NATIVE_BACKEND` selects the backend. Results on macOS 27.2.1 arm64, PHP 8.5.13 built from source (NTS, debug, ZTS). They predate the `Kinetis\` rename and `tests/077`, and were not re-run since:

- **Extension tests**, NTS / debug / ZTS, kqueue: 52/52 pass on each (no leaks reported on debug).
- **Extension tests 001 to 074**, NTS / debug / ZTS, poll and select: 50/50 pass on each.
- **Public API vs revolt/event-loop v1.1.0**, NTS / debug / ZTS, kqueue: identical.
- **revolt/event-loop v1.1.0 PHPUnit suite** (known gaps excluded), NTS / debug / ZTS, kqueue, poll and select: pre-rename results (`Revolt\` names, before the expected-failure handling): 768 tests, 0 failures, 307 skipped on each. Not re-run since; expected now: exits 0 with the 2 expected `testLoopException` failures.
- **amphp/amp v3.1.3**, debug / ZTS, kqueue, poll and select: OK (96 tests) on each.
- **amphp/amp v3.1.3**, NTS, kqueue, poll and select: 95/96. `CompositeCancellationTest::testBenchmark` fails in most full-suite runs, on every backend (see [below](#amphpamps-testbenchmark)).
- **amphp/byte-stream v2.1.4**, NTS / debug / ZTS, kqueue, poll and select: 147/148, 1 skipped. `testUploadBiggerBlockSecure` needs `httpbin.org`, which the test host could not reach.

### amphp/amp's testBenchmark

`CompositeCancellationTest::testBenchmark` asserts that `memory_get_usage(true)`, counted in 2 MB chunks, never grows after its 11th iteration. It is not a leak: the memory that iterations leave behind is the same with the extension and with userland Revolt, and the test passes when run alone (80/80 runs, every backend). With the extension, the cycle collector runs every third iteration instead of every second (less garbage-root churn), so the iterations' peak is higher; on macOS NTS, after the rest of the suite, that peak sits just below a chunk boundary, which a 0.1 MB drift present with userland Revolt as well then crosses. On Linux (Docker), the same suite passes.

## CI and releases

`.github/workflows/ci.yml` is the only workflow. It runs on every pull request (opened, reopened, or updated with new commits) and on every push to `main`; a new push to a pull request cancels its previous run. Each job runs the same script or Compose service as a local check:

1. `version` (`.github/scripts/release-version.sh`) compares `PHP_KINETIS_EVENTLOOP_VERSION` in `php_kinetis_eventloop.h` with the highest `v*` tag, by SemVer precedence. A higher version without a `-dev` suffix means `release=true`; the same version, or a `-dev` one, means no release; a lower one fails the run. On a pull request, the run summary says whether merging releases, and which version.
2. The pre-built binaries, on every run: Linux x86_64 and arm64 (`ubuntu-24.04`, `ubuntu-24.04-arm`), glibc (Debian bookworm images) and musl (Alpine images), with `.github/scripts/build-linux-binary.sh`, and macOS arm64 on setup-php's PHP, with `scripts/macos-test.sh`; each for PHP 8.4 / 8.5 / 8.6, NTS and ZTS, 30 in all. Each binary is built once, the `.phpt` tests run against it, and `.github/scripts/package-binary.sh` zips it and checks its name with PIE's own name builder on the same PHP. The zips are kept as artifacts only when the run releases.
3. On a debug PHP (`docker/build-debug-php.sh`) for 8.4 / 8.5 / 8.6: the `test-debug` and `revolt-suite-debug` Compose services, which fail on leaked memory and failed engine assertions. setup-php's `debug` option only adds debugging symbols, so it would not catch them.
4. In the official `php:8.4-cli`, `php:8.5-cli`, `php:8.6-nts` and `php:8.6-zts` images: the `revolt-suite`, `revolt-suite-poll`, `revolt-suite-select`, `test-poll`, `test-select`, `amp`, `byte-stream`, `api-diff` and `pie` Compose services, one step each.
5. `publish`, only for a push to `main` with `release=true` and once every other job has passed: it downloads the 30 tested zips (nothing is rebuilt), writes `SHA256SUMS`, creates the tag `vX.Y.Z` on the pushed commit, then the GitHub release with the zips, `SHA256SUMS` and notes generated from the merged pull requests. A version with a pre-release suffix (`1.1.0-rc.1`) makes a GitHub pre-release. Publishing runs one at a time; a re-run finds its own tag and goes on, and stops if the tag exists on another commit or the release already exists. Only this job can write to the repository.

CI picks the PHP with two Compose variables. They change the image of every service without a version in its name, and left unset they mean PHP 8.5: `KINETIS_EVENTLOOP_PHP_IMAGE=php:8.6-nts KINETIS_EVENTLOOP_IMAGE_TAG=8.6 docker compose run --rm amp`.

## Development and release flow

1. Develop at `X.Y.Z-dev` in `php_kinetis_eventloop.h` (`PHP_KINETIS_EVENTLOOP_VERSION`), higher than the last release: after `v1.0.0`, `1.0.1-dev` or `1.1.0-dev`.
2. To release, bump it to `X.Y.Z` (or a pre-release such as `X.Y.Z-rc.1`) in a pull request. Its CI summary shows "will release vX.Y.Z".
3. Merging to `main` runs CI on the merge commit; once everything passes, it tags `vX.Y.Z` and publishes the release with the pre-built binaries.
4. Go back to a `-dev` version higher than the release. Pre-release identifiers compare as SemVer says: numeric ones (`rc.10` after `rc.9`) numerically, others in ASCII order (`rc10` sorts before `rc9`), and a `-dev` version sorts before its release (`1.1.0-dev` < `1.1.0`).

`kinetis_eventloop_arginfo.h` is generated from `kinetis_eventloop.stub.php` with php-src's `build/gen_stub.php`: `docker run --rm -v "$PWD":/ext -w /ext php:8.5-cli-alpine sh docker/gen-stub.sh`.
