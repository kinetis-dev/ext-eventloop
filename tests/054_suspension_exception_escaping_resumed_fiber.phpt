--TEST--
Suspension: an exception escaping a fiber resumed by a suspension
--EXTENSIONS--
kinetis_eventloop
--FILE--
<?php

use Kinetis\EventLoop;

// Without an error handler: UncaughtThrowable from run(), naming the resume.
$fiber = new Fiber(function () {
    $s = EventLoop::getSuspension();
    EventLoop::defer(fn () => $s->resume());
    $s->suspend();
    throw new RuntimeException('escaped');
});
$fiber->start();

try {
    EventLoop::run();
} catch (Kinetis\EventLoop\UncaughtThrowable $e) {
    echo get_class($e), ": ", $e->getMessage(), "\n";
    echo get_class($e->getPrevious()), ": ", $e->getPrevious()->getMessage(), "\n";
}
var_dump($fiber->isTerminated());

// With an error handler: it receives the exception, the loop goes on.
EventLoop::setErrorHandler(function (Throwable $e) {
    echo "handler: ", get_class($e), ": ", $e->getMessage(), "\n";
});

$fiber = new Fiber(function () {
    $s = EventLoop::getSuspension();
    EventLoop::defer(fn () => $s->resume());
    $s->suspend();
    throw new LogicException('handled');
});
$fiber->start();
EventLoop::defer(function () { echo "loop continues\n"; });
EventLoop::run();

// An exception thrown into the fiber and not caught there escapes the same way.
$fiber = new Fiber(function () {
    $s = EventLoop::getSuspension();
    EventLoop::defer(fn () => $s->throw(new DomainException('thrown in')));
    $s->suspend();
});
$fiber->start();
EventLoop::run();
var_dump($fiber->isTerminated());

?>
--EXPECT--
Kinetis\EventLoop\UncaughtThrowable: Uncaught RuntimeException thrown in event loop callback Kinetis\EventLoop\Internal\DriverSuspension::resumeFiber; use Kinetis\EventLoop::setErrorHandler() to gracefully handle such exceptions: escaped
RuntimeException: escaped
bool(true)
handler: LogicException: handled
loop continues
handler: DomainException: thrown in
bool(true)
