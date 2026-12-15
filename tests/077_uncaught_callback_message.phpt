--TEST--
UncaughtThrowable: the exact message for an exception thrown in a callback, including TracingDriver's wrapped callbacks
--DESCRIPTION--
docker/revolt-suite-check.php accepts revolt/event-loop's two testLoopException
failures because this message names Kinetis\EventLoop\Internal\CallbackFiber::invokeWrapped
where userland Revolt names its TracingDriver closure. This test pins the
text, so that a change to it is caught here and not only by that checker.
--EXTENSIONS--
kinetis_eventloop
--FILE--
<?php

use Kinetis\EventLoop\Driver\NativeDriver;
use Kinetis\EventLoop\Driver\TracingDriver;
use Kinetis\EventLoop\UncaughtThrowable;

function run_and_report(string $label, Kinetis\EventLoop\Driver $driver): void
{
    try {
        $driver->run();
        echo "$label: run() returned\n";
    } catch (UncaughtThrowable $uncaught) {
        echo "$label:\n", $uncaught->getMessage(), "\n";
        echo 'previous: ', $uncaught->getPrevious()::class, ' "', $uncaught->getPrevious()->getMessage(), "\"\n";
    }
}

// The scenario of revolt/event-loop's DriverTest::testLoopException.
$tracing = new TracingDriver(new NativeDriver());
$tracing->defer(function () use ($tracing): void {
    $tracing->defer(function (): void {
        throw new RuntimeException('test');
    });
});
run_and_report('TracingDriver, defer() in the next tick', $tracing);

$tracing = new TracingDriver(new NativeDriver());
$tracing->delay(0, function (): void {
    throw new LogicException('from a delay');
});
run_and_report('TracingDriver, delay()', $tracing);

$native = new NativeDriver();
$native->defer(function (): void {
    throw new RuntimeException('plain callback');
});
run_and_report('NativeDriver, defer()', $native);

?>
--EXPECTF--
TracingDriver, defer() in the next tick:
Uncaught RuntimeException thrown in event loop callback Kinetis\EventLoop\Internal\CallbackFiber::invokeWrapped; use Kinetis\EventLoop::setErrorHandler() to gracefully handle such exceptions: test
previous: RuntimeException "test"
TracingDriver, delay():
Uncaught LogicException thrown in event loop callback Kinetis\EventLoop\Internal\CallbackFiber::invokeWrapped; use Kinetis\EventLoop::setErrorHandler() to gracefully handle such exceptions: from a delay
previous: LogicException "from a delay"
NativeDriver, defer():
Uncaught RuntimeException thrown in event loop callback {closure%S} defined in %s077_uncaught_callback_message.php:%d; use Kinetis\EventLoop::setErrorHandler() to gracefully handle such exceptions: plain callback
previous: RuntimeException "plain callback"
