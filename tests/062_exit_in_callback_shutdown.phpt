--TEST--
Loop: exit() in a callback while {main} waits, with suspended fibers and pending callbacks
--EXTENSIONS--
kinetis_eventloop
--FILE--
<?php
use Kinetis\EventLoop;

class Noisy { public function __construct(public string $name) {} public function __destruct() { echo "destroyed {$this->name}\n"; } }

// exit() in a callback while {main} waits, with a suspended fiber, a fiber
// suspended in a callback and callbacks still pending.
$suspended = new Fiber(function () {
    $n = new Noisy('in a suspended fiber');
    EventLoop::getSuspension()->suspend();
});
$suspended->start();

EventLoop::defer(function () {
    $n = new Noisy('in a suspended callback');
    EventLoop::getSuspension()->suspend();
});
EventLoop::delay(10, function () { echo "never\n"; });
EventLoop::defer(function () {
    echo "exiting\n";
    exit(0);
});
EventLoop::defer(function () { echo "never either\n"; });

register_shutdown_function(function () {
    echo "shutdown: running ", var_export(EventLoop::getDriver()->isRunning(), true), "\n";
});

$n = new Noisy('held by main');
EventLoop::getSuspension()->suspend();
echo "not reached\n";
?>
--EXPECT--
exiting
shutdown: running false
destroyed held by main
destroyed in a suspended fiber
destroyed in a suspended callback
