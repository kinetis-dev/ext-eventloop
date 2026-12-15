--TEST--
Loop: run() from callbacks, microtasks and fibers, and run() continuing an interrupted loop
--EXTENSIONS--
kinetis_eventloop
--FILE--
<?php
use Kinetis\EventLoop;

function attempt(string $where, callable $fn): void {
    try {
        $fn();
        echo "$where: returned\n";
    } catch (Throwable $e) {
        echo "$where: ", get_class($e), ": ", $e->getMessage(), "\n";
    }
}

// From a callback (a fiber run by the loop).
EventLoop::defer(fn () => attempt('run() in a callback', fn () => EventLoop::run()));
EventLoop::defer(fn () => attempt('driver run() in a callback', fn () => EventLoop::getDriver()->run()));
// From a fiber started by a callback.
EventLoop::defer(function () {
    $f = new Fiber(fn () => attempt('run() in a fiber started by a callback', fn () => EventLoop::run()));
    $f->start();
});
// From a microtask.
EventLoop::queue(fn () => attempt('run() in a microtask', fn () => EventLoop::run()));
EventLoop::run();

// From a fiber outside of the loop.
$f = new Fiber(fn () => attempt('run() in a fiber outside of the loop', fn () => EventLoop::run()));
$f->start();

// From a fiber while {main} was resumed but the loop has not finished.
$main = EventLoop::getSuspension();
EventLoop::defer(fn () => $main->resume());
EventLoop::defer(function () { echo "pending callback ran\n"; });
$main->suspend();
echo "main resumed, running ", var_export(EventLoop::getDriver()->isRunning(), true), "\n";
$f = new Fiber(fn () => attempt('run() in a fiber while the loop is interrupted', fn () => EventLoop::run()));
$f->start();
// run() continues the interrupted loop.
attempt('run() from main continues the loop', fn () => EventLoop::run());
echo "running ", var_export(EventLoop::getDriver()->isRunning(), true), "\n";
?>
--EXPECT--
run() in a microtask: Error: The event loop is already running
run() in a callback: Error: The event loop is already running
driver run() in a callback: Error: The event loop is already running
run() in a fiber started by a callback: Error: The event loop is already running
run() in a fiber outside of the loop: Error: Can't call Kinetis\EventLoop\Internal\AbstractDriver::run() within a fiber (i.e., outside of {main})
main resumed, running true
run() in a fiber while the loop is interrupted: Error: Can't call Kinetis\EventLoop\Internal\AbstractDriver::run() within a fiber (i.e., outside of {main})
pending callback ran
run() from main continues the loop: returned
running false
