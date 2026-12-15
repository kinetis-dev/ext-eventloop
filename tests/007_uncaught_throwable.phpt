--TEST--
Without an error handler, or when the handler throws, run() throws UncaughtThrowable and the remaining callbacks run in the next run()
--EXTENSIONS--
kinetis_eventloop
--FILE--
<?php

use Kinetis\EventLoop;
use Kinetis\EventLoop\UncaughtThrowable;

function report(UncaughtThrowable $uncaught, \Throwable $expected): void
{
    echo $uncaught->getMessage(), "\n";
    printf("previous is the original: %s\n", json_encode($uncaught->getPrevious() === $expected));
}

echo "-- a deferred callback throws, no handler\n";
$original = new OutOfRangeException('index 7 is out of range');
EventLoop::defer(function () use ($original) {
    throw $original;
});
EventLoop::defer(function () {
    echo "deferred callback left over from the failed run()\n";
});
try {
    EventLoop::run();
    echo "run() returned\n";
} catch (UncaughtThrowable $uncaught) {
    report($uncaught, $original);
}
EventLoop::run();

echo "-- the error handler throws while handling a microtask's exception\n";
$fromHandler = new LengthException('handler gave up');
EventLoop::setErrorHandler(function (\Throwable $thrown) use ($fromHandler) {
    echo 'handling: ', $thrown->getMessage(), "\n";
    throw $fromHandler;
});
EventLoop::queue(function () {
    throw new UnderflowException('queue drained');
});
EventLoop::queue(function () {
    echo "microtask left over from the failed run()\n";
});
try {
    EventLoop::run();
    echo "run() returned\n";
} catch (UncaughtThrowable $uncaught) {
    report($uncaught, $fromHandler);
}
EventLoop::setErrorHandler(null);
EventLoop::run();

?>
--EXPECTF--
-- a deferred callback throws, no handler
Uncaught OutOfRangeException thrown in event loop callback {closure%S} defined in %s007_uncaught_throwable.php:%d; use Kinetis\EventLoop::setErrorHandler() to gracefully handle such exceptions: index 7 is out of range
previous is the original: true
deferred callback left over from the failed run()
-- the error handler throws while handling a microtask's exception
handling: queue drained
Uncaught LengthException thrown in event loop error handler {closure%S} defined in %s007_uncaught_throwable.php:%d: handler gave up
previous is the original: true
microtask left over from the failed run()
