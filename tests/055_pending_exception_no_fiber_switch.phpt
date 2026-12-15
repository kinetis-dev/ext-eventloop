--TEST--
A pending loop exception is not delivered into a fiber resumed by the next microtask
--EXTENSIONS--
kinetis_eventloop
--FILE--
<?php
use Kinetis\EventLoop;

EventLoop::setErrorHandler(function (Throwable $e) {
    echo "handler: ", get_class($e), ": ", $e->getMessage(), "\n";
});

$suspension = null;
$fiber = new Fiber(function () use (&$suspension) {
    $suspension = EventLoop::getSuspension();
    try {
        $suspension->suspend();
        echo "fiber resumed\n";
    } catch (Throwable $e) {
        echo "fiber caught: ", get_class($e), ": ", $e->getMessage(), "\n";
    }
    echo "fiber end\n";
});
$fiber->start();

EventLoop::defer(function () use (&$suspension) {
    // The error handler's fiber cannot start: its exception stays pending
    // while the queued resume of the suspended fiber is next.
    EventLoop::queue(function () {
        ini_set('fiber.stack_size', '1');
        throw new Exception('boom');
    });
    $suspension->resume();
});

try {
    EventLoop::run();
} catch (Throwable $e) {
    echo "run threw: ", get_class($e), ": ", $e->getMessage(), "\n";
}
echo "done\n";
?>
--EXPECTF--
run threw: Exception: Fiber stack size is too small, it needs to be at least %d bytes
done
