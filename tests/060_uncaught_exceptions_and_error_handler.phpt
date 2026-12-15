--TEST--
Loop: uncaught callback exceptions from run() and {main} suspend(), the error handler
--EXTENSIONS--
kinetis_eventloop
--FILE--
<?php
use Kinetis\EventLoop;

// run(): an uncaught callback exception, wrapped.
EventLoop::defer(function () { throw new RuntimeException('from run'); });
EventLoop::defer(function () { echo "the next callback stays queued\n"; });
try {
    EventLoop::run();
} catch (Kinetis\EventLoop\UncaughtThrowable $e) {
    echo get_class($e), ": ", $e->getMessage(), "\n";
    echo "  previous: ", get_class($e->getPrevious()), "\n";
}
echo "running after the exception: ", var_export(EventLoop::getDriver()->isRunning(), true), "\n";
EventLoop::run();

// {main} suspend(): the same exception thrown from suspend().
$main = EventLoop::getSuspension();
EventLoop::defer(function () { throw new LogicException('from suspend'); });
try {
    $main->suspend();
} catch (Kinetis\EventLoop\UncaughtThrowable $e) {
    echo get_class($e), ": ", $e->getMessage(), "\n";
}

// A microtask exception.
EventLoop::queue(function () { throw new DomainException('from a microtask'); });
try {
    EventLoop::run();
} catch (Kinetis\EventLoop\UncaughtThrowable $e) {
    echo get_class($e), ": ", $e->getMessage(), "\n";
}

// An UncaughtThrowable thrown by a callback is not wrapped again.
EventLoop::defer(function () {
    throw Kinetis\EventLoop\UncaughtThrowable::throwingCallback(fn () => null, new Exception('inner'));
});
try {
    EventLoop::run();
} catch (Kinetis\EventLoop\UncaughtThrowable $e) {
    echo get_class($e), ": ", get_class($e->getPrevious()), "\n";
}

// Non-null return.
EventLoop::defer(fn () => 42);
try {
    EventLoop::run();
} catch (Kinetis\EventLoop\UncaughtThrowable $e) {
    echo get_class($e->getPrevious()), "\n";
}

// Error handler: receives the exception, the loop goes on.
EventLoop::setErrorHandler(function (Throwable $e) {
    echo "handler: ", get_class($e), ": ", $e->getMessage(), ", in fiber ", var_export(Fiber::getCurrent() !== null, true), "\n";
});
EventLoop::defer(function () { throw new RuntimeException('handled'); });
EventLoop::defer(function () { echo "after the handled one\n"; });
EventLoop::run();

// The error handler throwing: wrapped as thrown by the handler.
EventLoop::setErrorHandler(function (Throwable $e) {
    throw new LogicException('handler threw');
});
EventLoop::defer(function () { throw new RuntimeException('original'); });
try {
    EventLoop::run();
} catch (Kinetis\EventLoop\UncaughtThrowable $e) {
    echo get_class($e), ": ", $e->getMessage(), "\n";
}
// {main}'s suspension is dead since an uncaught exception left its suspend().
try {
    $main->suspend();
} catch (Error $e) {
    echo get_class($e), ": ", $e->getMessage(), "\n";
}
$main = EventLoop::getSuspension();
try {
    EventLoop::defer(function () { throw new RuntimeException('original 2'); });
    $main->suspend();
} catch (Kinetis\EventLoop\UncaughtThrowable $e) {
    echo "from suspend: ", get_class($e->getPrevious()), ": ", $e->getPrevious()->getMessage(), "\n";
}
EventLoop::setErrorHandler(null);
?>
--EXPECTF--
Kinetis\EventLoop\UncaughtThrowable: Uncaught RuntimeException thrown in event loop callback {closure:%s:5} defined in %s:5; use Kinetis\EventLoop::setErrorHandler() to gracefully handle such exceptions: from run
  previous: RuntimeException
running after the exception: true
the next callback stays queued
Kinetis\EventLoop\UncaughtThrowable: Uncaught LogicException thrown in event loop callback {closure:%s:18} defined in %s:18; use Kinetis\EventLoop::setErrorHandler() to gracefully handle such exceptions: from suspend
Kinetis\EventLoop\UncaughtThrowable: Uncaught DomainException thrown in event loop callback {closure:%s:26} defined in %s:26; use Kinetis\EventLoop::setErrorHandler() to gracefully handle such exceptions: from a microtask
Kinetis\EventLoop\UncaughtThrowable: Exception
Kinetis\EventLoop\InvalidCallbackError
handler: RuntimeException: handled, in fiber true
after the handled one
Kinetis\EventLoop\UncaughtThrowable: Uncaught LogicException thrown in event loop error handler {closure:%s:60} defined in %s:60: handler threw
Error: Suspension cannot be suspended after an uncaught exception is thrown from the event loop
from suspend: LogicException: handler threw
