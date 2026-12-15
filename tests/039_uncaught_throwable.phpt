--TEST--
UncaughtThrowable static constructors wrap the original throwable as previous
--EXTENSIONS--
kinetis_eventloop
--FILE--
<?php

use Kinetis\EventLoop;
use Kinetis\EventLoop\UncaughtThrowable;

$closure = function () {};
$previous = new LogicException("original");

$e = UncaughtThrowable::throwingCallback($closure, $previous);
var_dump($e instanceof Error, $e->getPrevious() === $previous, $e->getCode());
echo $e->getMessage(), "\n";

$e = UncaughtThrowable::throwingErrorHandler($closure, new class ("") extends Exception {});
echo $e->getMessage(), "\n";

try {
    new UncaughtThrowable("x", $closure, $previous);
} catch (Error $e) {
    echo $e->getMessage(), "\n";
}

// An UncaughtThrowable thrown by a callback is rethrown as is.
$thrown = UncaughtThrowable::throwingCallback($closure, $previous);
EventLoop::defer(function () use ($thrown) {
    throw $thrown;
});

try {
    EventLoop::run();
} catch (UncaughtThrowable $e) {
    var_dump($e === $thrown);
}

// Exceptions from first-class callables report the method.
final class Handler
{
    public function handle(): void
    {
        throw new DomainException("from method");
    }
}

EventLoop::defer((new Handler)->handle(...));

try {
    EventLoop::run();
} catch (UncaughtThrowable $e) {
    echo $e->getMessage(), "\n";
}

?>
--EXPECTF--
bool(true)
bool(true)
int(0)
Uncaught LogicException thrown in event loop callback {closure%S} defined in %s039_uncaught_throwable.php:%d; use Kinetis\EventLoop::setErrorHandler() to gracefully handle such exceptions: original
Uncaught Exception@anonymous@%s thrown in event loop error handler {closure%S} defined in %s039_uncaught_throwable.php:%d
Call to private Kinetis\EventLoop\UncaughtThrowable::__construct() from global scope
bool(true)
Uncaught DomainException thrown in event loop callback Handler::handle defined in %s039_uncaught_throwable.php:%d; use Kinetis\EventLoop::setErrorHandler() to gracefully handle such exceptions: from method
