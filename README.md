<p align="center">
  <img src="logo.svg" alt="Kinetis" width="420">
</p>

<p align="center">
  <strong>kinetis/ext-eventloop</strong>
  <br>
  <strong>A native PHP event loop in C, with the API of revolt/event-loop</strong>
</p>

<p align="center">
  <a href="https://packagist.org/packages/kinetis/ext-eventloop"><img src="https://img.shields.io/packagist/v/kinetis/ext-eventloop?label=version" alt="Packagist Version"></a>
  <a href="https://packagist.org/packages/kinetis/ext-eventloop"><img src="https://img.shields.io/packagist/dt/kinetis/ext-eventloop" alt="Packagist Downloads"></a>
  <a href="https://packagist.org/packages/kinetis/ext-eventloop"><img src="https://img.shields.io/packagist/php-v/kinetis/ext-eventloop" alt="PHP Version"></a>
  <a href="https://packagist.org/packages/kinetis/ext-eventloop"><img src="https://img.shields.io/packagist/l/kinetis/ext-eventloop" alt="License"></a>
  <a href="https://github.com/kinetis-dev/ext-eventloop/actions/workflows/ci.yml"><img src="https://github.com/kinetis-dev/ext-eventloop/actions/workflows/ci.yml/badge.svg" alt="CI"></a>
</p>

---

Part of [Kinetis](https://kinetis.dev/), a non-blocking PHP framework for
API-first applications. This package is developed in its own repository,
[kinetis-dev/ext-eventloop](https://github.com/kinetis-dev/ext-eventloop),
not in the [kinetis-dev/kinetis](https://github.com/kinetis-dev/kinetis)
monorepo. It does not depend on Kinetis: any application or library
built on revolt/event-loop or amphp can use it, through the
[Revolt bridge](#using-it-with-revolt-and-amphp-code).

A PHP extension, `kinetis_eventloop`, that implements an event loop in C
with the API of [revolt/event-loop](https://github.com/revoltphp/event-loop)
1.x (v1.1.0), under the `Kinetis\` namespace. Once the extension is
loaded, `Kinetis\EventLoop`, `Kinetis\EventLoop\Driver`, `Suspension`,
`FiberLocal`, `DriverFactory`, the drivers and the exception classes are
all defined by the extension. The event loop, its fibers and the I/O
multiplexing (epoll, kqueue, poll or select) run in C, with Revolt's
semantics: callback fibers, `{main}` suspensions, `UncaughtThrowable`,
error handlers, callback ordering, and identifiers.

## What it guarantees

- **Revolt's API, one to one.** The classes, methods, parameter names,
  types, defaults, constants and finality are those of revolt/event-loop
  v1.1.0, with `Kinetis\` in place of `Revolt\`: `Revolt\EventLoop` is
  `Kinetis\EventLoop`, `Revolt\EventLoop\Driver` is
  `Kinetis\EventLoop\Driver`, and so on. A reflection test and a diff
  against the userland package check it.
- **Revolt's own tests run against it.** revolt/event-loop's PHPUnit
  suite, and the suites of amphp/amp and amphp/byte-stream, run against
  the extension; [Verification](docs/technical.md#verification) lists
  the results, the known gaps it excludes and the two expected failures.
- **A native default driver.** `NativeDriver` watches streams with epoll,
  kqueue, poll or select, whichever is best available, and handles
  signals itself with `sigaction()`.
- **Forked children keep a working loop.** After `pcntl_fork()`, a child
  can keep using the loop it inherited, with every backend.

## Performance

An amphp HTTP server built with Kinetis served about 14% more requests
per second on the extension than on userland revolt/event-loop with
ext-event. The two builds differed only in the event loop. Over
TechEmpower-style tests on MySQL, at concurrency 16 to 256, with 4
rounds:

- **Faster everywhere:** the extension won all 120 comparisons, by
  1.05× to 1.31×.
- **Most with database I/O:** +16-22% on db, fortunes and updates,
  +10-15% on queries, and +6-8% on json and plaintext.
- **Lower tail latency:** p99 was 10% lower (median 8.7 ms against
  10.6 ms).
- **Same resources:** CPU use was about equal, and memory 1.3% lower.

The figures come from one arm64 machine, in containers, so the ratio is
what counts, not the absolute throughput.
[Performance](docs/technical.md#performance) describes the setup, the
method and the full results.

## Installation

```sh
pie install kinetis/ext-eventloop
```

PIE unpacks the pre-built binaries with PHP's zip extension or the
`unzip` command. Images without either, such as the Debian-based
official PHP images, need `apt-get install unzip` first.

[Installation](docs/technical.md#installation) covers the requirements,
the development branch, building from source and Docker.

## Drivers

The default driver is the extension's own `NativeDriver`, which watches
streams with the best native backend available (epoll, kqueue, poll or
select) and handles signals itself. `StreamSelectDriver`,
`TracingDriver` and userland drivers work as in Revolt. `EvDriver`,
`EventDriver`, `UvDriver` and `IoPollDriver` are never supported, even
if ext-ev, ext-event or ext-uv is loaded. A userland driver cannot
extend `Kinetis\EventLoop\Internal\AbstractDriver`, which is
`@internal` in Revolt: the class exists but cannot be extended, and its
protected hooks, `DriverCallback`, `TimerQueue` and `ClosureHelper` do
not exist.
[Drivers](docs/technical.md#drivers) describes each driver, the
environment variables and how the backend is chosen.

## Usage

Require the extension, so Composer's platform check fails loudly if it
is missing:

```json
{
    "require": {
        "ext-kinetis_eventloop": "*"
    }
}
```

```php
<?php

use Kinetis\EventLoop;

EventLoop::defer(function (string $callbackId): void {
    echo "Deferred callback executed\n";
});

$id = EventLoop::repeat(0.5, function (): void {
    echo "Tick\n";
});

EventLoop::delay(1.5, function () use ($id): void {
    EventLoop::cancel($id);
});

$suspension = EventLoop::getSuspension();
EventLoop::delay(2, fn () => $suspension->resume('done'));
echo $suspension->suspend(), "\n"; // runs the loop until resumed

EventLoop::run();
```

The [Revolt documentation](https://revolt.run) applies, with `Kinetis\`
in place of `Revolt\`. An IDE stub with Revolt's docblocks under the
`Kinetis\` names is in
[`stubs/kinetis_eventloop.php`](stubs/kinetis_eventloop.php).

## Using it with Revolt and amphp code

The bridge package
[`kinetis/eventloop-revolt-bridge`](https://github.com/kinetis-dev/eventloop-revolt-bridge)
restores the `Revolt\` names: when Composer's autoloader loads, it
aliases each `Revolt\` class to its `Kinetis\` class with
`class_alias()`, so `instanceof`, `catch` and type declarations see the
same classes, and it declares `replace: revolt/event-loop`, so that
Composer does not install the userland package. Code written against Revolt,
including [amphp](https://amphp.org) v3, then runs unchanged.

## Differences from revolt/event-loop

Code written for Revolt runs unchanged, but a few details differ, such
as error messages, stack traces and how buffered stream data is
detected.
[Differences from revolt/event-loop](docs/technical.md#differences-from-revoltevent-loop)
lists each one, with the tests that pin them.

## License

MIT. See [LICENSE](LICENSE).
