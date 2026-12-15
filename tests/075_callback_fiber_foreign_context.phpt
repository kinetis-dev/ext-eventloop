--TEST--
Internal\CallbackFiber's private methods refuse a context they were not made for
--DESCRIPTION--
The contexts of the callback fiber, of the error handler fiber and of
TracingDriver's wrappers are Internal\CallbackFiber objects, reachable through
debug_backtrace(DEBUG_BACKTRACE_PROVIDE_OBJECT): calling a private method
through reflection on a context made for another one, or outside of its fiber,
must throw, never read the context's owner as another type. (The context of
StreamSelectDriver's stream_select() error handler is only installed while
stream_select() runs, without user code.)
--EXTENSIONS--
kinetis_eventloop
--FILE--
<?php

use Kinetis\EventLoop;
use Kinetis\EventLoop\Internal\CallbackFiber;

$contexts = [];

function capture(string $name, string $function): void {
    foreach (debug_backtrace(DEBUG_BACKTRACE_PROVIDE_OBJECT) as $frame) {
        if (($frame['class'] ?? '') === CallbackFiber::class && $frame['function'] === $function) {
            $GLOBALS['contexts'][$name] = $frame['object'];
            if ($function !== 'invokeWrapped') {
                // Again, from inside its own fiber.
                try {
                    (new ReflectionMethod(CallbackFiber::class, $function))->invoke($frame['object']);
                    echo "$name, $function() from inside: returned\n";
                } catch (Error $e) {
                    echo "$name, $function() from inside: ", $e->getMessage(), "\n";
                }
            }
            return;
        }
    }
    echo "no $function frame\n";
}

EventLoop::defer(function (): void {
    capture('callback', 'run');
});
EventLoop::setErrorHandler(function (): void {
    capture('error handler', 'runErrorHandler');
});
EventLoop::defer(function (): void {
    throw new Exception('to the error handler');
});
EventLoop::run();
EventLoop::setErrorHandler(null);

EventLoop::setDriver(new EventLoop\Driver\TracingDriver(new EventLoop\Driver\NativeDriver()));
EventLoop::defer(function (): void {
    capture('tracing wrapper', 'invokeWrapped');
});
EventLoop::run();

$calls = [
    'run' => [],
    'runErrorHandler' => [],
    'invokeWrapped' => ['a'],
    'handleStreamSelectError' => [2, 'stream_select(): message'],
];

foreach ($contexts as $name => $context) {
    foreach ($calls as $method => $args) {
        try {
            $result = (new ReflectionMethod(CallbackFiber::class, $method))->invoke($context, ...$args);
            echo "$name, $method(): returned ", var_export($result, true), "\n";
        } catch (Throwable $e) {
            echo "$name, $method(): ", get_class($e), ": ", $e->getMessage(), "\n";
        }
    }
}

foreach (['mainFiber' => [], 'ignoreError' => [1, 'x'], 'throwSignalRegistrationError' => [1, 'x']] as $method => $args) {
    try {
        $result = (new ReflectionMethod(CallbackFiber::class, $method))->invoke(null, ...$args);
        echo "static $method(): returned ", var_export($result, true), "\n";
    } catch (Throwable $e) {
        echo "static $method(): ", get_class($e), ": ", $e->getMessage(), "\n";
    }
}
echo "end\n";
?>
--EXPECT--
callback, run() from inside: Kinetis\EventLoop\Internal\CallbackFiber::run() can only run as the body of its own fiber
error handler, runErrorHandler() from inside: Kinetis\EventLoop\Internal\CallbackFiber::runErrorHandler() can only run as the body of its own fiber
callback, run(): Error: Kinetis\EventLoop\Internal\CallbackFiber::run() can only run as the body of its own fiber
callback, runErrorHandler(): Error: Kinetis\EventLoop\Internal\CallbackFiber::runErrorHandler() cannot be called on this context
callback, invokeWrapped(): Error: Kinetis\EventLoop\Internal\CallbackFiber::invokeWrapped() cannot be called on this context
callback, handleStreamSelectError(): Error: Kinetis\EventLoop\Internal\CallbackFiber::handleStreamSelectError() cannot be called on this context
error handler, run(): Error: Kinetis\EventLoop\Internal\CallbackFiber::run() cannot be called on this context
error handler, runErrorHandler(): Error: Kinetis\EventLoop\Internal\CallbackFiber::runErrorHandler() can only run as the body of its own fiber
error handler, invokeWrapped(): Error: Kinetis\EventLoop\Internal\CallbackFiber::invokeWrapped() cannot be called on this context
error handler, handleStreamSelectError(): Error: Kinetis\EventLoop\Internal\CallbackFiber::handleStreamSelectError() cannot be called on this context
tracing wrapper, run(): Error: Kinetis\EventLoop\Internal\CallbackFiber::run() cannot be called on this context
tracing wrapper, runErrorHandler(): Error: Kinetis\EventLoop\Internal\CallbackFiber::runErrorHandler() cannot be called on this context
tracing wrapper, invokeWrapped(): returned NULL
tracing wrapper, handleStreamSelectError(): Error: Kinetis\EventLoop\Internal\CallbackFiber::handleStreamSelectError() cannot be called on this context
static mainFiber(): returned NULL
static ignoreError(): returned true
static throwSignalRegistrationError(): Kinetis\EventLoop\UnsupportedFeatureException: Failed to register signal handler; Errno: 1; x
end
