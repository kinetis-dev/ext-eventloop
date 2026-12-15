--TEST--
Suspension: suspend() from {main} and from a fiber, wrong fiber, force-closed fiber
--EXTENSIONS--
kinetis_eventloop
--FILE--
<?php

use Kinetis\EventLoop;

// {main}: runs the loop until resumed.
$main = EventLoop::getSuspension();
EventLoop::defer(fn () => $main->resume('main resumed'));
echo $main->suspend(), "\n";

EventLoop::defer(fn () => $main->throw(new Exception('main thrown')));
try {
    $main->suspend();
} catch (Exception $e) {
    echo get_class($e), ": ", $e->getMessage(), "\n";
}

// A fiber: suspends the fiber only.
$fiber = new Fiber(function () {
    $s = EventLoop::getSuspension();
    EventLoop::defer(fn () => $s->resume('fiber resumed'));
    echo $s->suspend(), "\n";

    $s = EventLoop::getSuspension();
    EventLoop::defer(fn () => $s->throw(new LogicException('fiber thrown')));
    try {
        $s->suspend();
    } catch (LogicException $e) {
        echo get_class($e), ": ", $e->getMessage(), "\n";
    }
});
$fiber->start();
echo "fiber started\n";
EventLoop::run();
var_dump($fiber->isTerminated());

// A fiber's suspension suspended from {main}.
$fiberSuspension = null;
$fiber = new Fiber(function () use (&$fiberSuspension) {
    $fiberSuspension = EventLoop::getSuspension();
    Fiber::suspend();
});
$fiber->start();
try {
    $fiberSuspension->suspend();
} catch (Error $e) {
    echo get_class($e), ": ", $e->getMessage(), "\n";
}

// Suspending in a fiber being destroyed: the FiberError of Fiber::suspend().
$fiber = new Fiber(function () {
    try {
        Fiber::suspend();
    } finally {
        try {
            EventLoop::getSuspension()->suspend();
        } catch (FiberError $e) {
            echo get_class($e), ": ", $e->getMessage(), "\n";
        }
    }
});
$fiber->start();
unset($fiber);
echo "done\n";

?>
--EXPECT--
main resumed
Exception: main thrown
fiber started
fiber resumed
LogicException: fiber thrown
bool(true)
Error: Must not call suspend() from another fiber
FiberError: Cannot suspend in a force-closed fiber
done
