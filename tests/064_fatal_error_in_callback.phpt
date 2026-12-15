--TEST--
Loop: a fatal error in a callback leaves the loop usable from a shutdown function
--EXTENSIONS--
kinetis_eventloop
--FILE--
<?php
use Kinetis\EventLoop;

// A fatal error (memory exhaustion) in a callback: the loop is left; a shutdown
// function can still use it.
ini_set('memory_limit', '8M');

register_shutdown_function(function () {
    echo "shutdown: running ", var_export(EventLoop::getDriver()->isRunning(), true), "\n";
    EventLoop::defer(function () { echo "callback in shutdown, in fiber ", var_export(Fiber::getCurrent() !== null, true), "\n"; });
    EventLoop::run();
    $s = EventLoop::getSuspension();
    EventLoop::defer(fn () => $s->resume('suspend in shutdown'));
    echo $s->suspend(), "\n";
});

EventLoop::defer(function () {
    echo "allocating\n";
    $a = str_repeat('x', 64 * 1024 * 1024);
});
EventLoop::defer(function () { echo "never\n"; });
EventLoop::run();
?>
--EXPECTF--
allocating

Fatal error: Allowed memory size of %d bytes exhausted%s on line 19
%Ashutdown: running false
never
callback in shutdown, in fiber true
suspend in shutdown
