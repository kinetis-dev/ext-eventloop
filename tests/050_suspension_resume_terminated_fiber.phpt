--TEST--
Suspension: a queued resume() or throw() of a fiber that terminated meanwhile is ignored
--EXTENSIONS--
kinetis_eventloop
--FILE--
<?php

use Kinetis\EventLoop;

// resume(): the fiber is finished by a direct Fiber::resume() before the queued resume runs.
$suspension = null;
$fiber = new Fiber(function () use (&$suspension) {
    $suspension = EventLoop::getSuspension();
    echo "suspended, got: ", var_export($suspension->suspend(), true), "\n";
});
$fiber->start();

EventLoop::defer(function () use (&$suspension, $fiber) {
    $suspension->resume('from the loop');
    $fiber->resume('direct');
    var_dump($fiber->isTerminated());
});
EventLoop::run();
echo "resume: no error\n";

// throw(): the same with an exception.
$suspension = null;
$fiber = new Fiber(function () use (&$suspension) {
    $suspension = EventLoop::getSuspension();
    echo "suspended, got: ", var_export($suspension->suspend(), true), "\n";
});
$fiber->start();

EventLoop::defer(function () use (&$suspension, $fiber) {
    $suspension->throw(new Exception('never thrown'));
    $fiber->resume('direct');
    var_dump($fiber->isTerminated());
});
EventLoop::run();
echo "throw: no error\n";

?>
--EXPECT--
suspended, got: 'direct'
bool(true)
resume: no error
suspended, got: 'direct'
bool(true)
throw: no error
