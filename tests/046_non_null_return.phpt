--TEST--
Callbacks returning a non-null value raise InvalidCallbackError (wrapped in UncaughtThrowable)
--EXTENSIONS--
kinetis_eventloop
--FILE--
<?php

use Kinetis\EventLoop;
use Kinetis\EventLoop\InvalidCallbackError;
use Kinetis\EventLoop\UncaughtThrowable;

$id = EventLoop::defer(fn () => 42);

try {
    EventLoop::run();
} catch (UncaughtThrowable $e) {
    $previous = $e->getPrevious();
    var_dump($previous instanceof InvalidCallbackError);
    var_dump($previous->getCode() === InvalidCallbackError::E_NONNULL_RETURN);
    var_dump($previous->getCallbackId() === $id);
}

EventLoop::setErrorHandler(function (Throwable $e) {
    echo get_class($e), "\n";
});
EventLoop::delay(0, fn () => "not null");
EventLoop::queue(fn () => "microtask return values are ignored");
EventLoop::run();

?>
--EXPECT--
bool(true)
bool(true)
bool(true)
Kinetis\EventLoop\InvalidCallbackError
