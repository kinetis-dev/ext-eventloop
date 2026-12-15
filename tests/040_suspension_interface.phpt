--TEST--
Suspension: resume(), throw() and error cases match revolt/event-loop
--EXTENSIONS--
kinetis_eventloop
--FILE--
<?php

use Kinetis\EventLoop;

// Within a fiber.
$fiber = new Fiber(function () {
    $suspension = EventLoop::getSuspension();
    var_dump($suspension === EventLoop::getSuspension());

    EventLoop::defer(fn () => $suspension->resume("value"));
    echo "resumed with: ", $suspension->suspend(), "\n";

    EventLoop::defer(fn () => $suspension->throw(new RuntimeException("thrown")));
    try {
        $suspension->suspend();
    } catch (RuntimeException $e) {
        echo "caught: ", $e->getMessage(), "\n";
    }

    try {
        $suspension->resume();
    } catch (Error $e) {
        echo $e->getMessage(), "\n";
    }

    try {
        $suspension->throw(new Exception());
    } catch (Error $e) {
        echo $e->getMessage(), "\n";
    }

    return $suspension;
});

$fiber->start();
EventLoop::run();
$suspension = $fiber->getReturn();

// Suspending from another fiber.
try {
    $suspension->suspend();
} catch (Error $e) {
    echo $e->getMessage(), "\n";
}

// Callbacks receive extra arguments; resume() accepts them like a userland method.
[$a, $b] = stream_socket_pair(STREAM_PF_UNIX, STREAM_SOCK_STREAM, STREAM_IPPROTO_IP);
fwrite($b, "x");
$main = EventLoop::getSuspension();
$id = EventLoop::onReadable($a, $main->resume(...));
var_dump($main->suspend() === $id);
EventLoop::cancel($id);

// Uncaught exceptions interrupt {main} suspensions.
$main = EventLoop::getSuspension();
EventLoop::queue(fn () => throw new LogicException("in queue"));
try {
    $main->suspend();
} catch (Kinetis\EventLoop\UncaughtThrowable $e) {
    echo get_class($e->getPrevious()), ": ", $e->getPrevious()->getMessage(), "\n";
}
$main->resume(); // ignored, dead {main} suspension

$main = EventLoop::getSuspension();
EventLoop::defer(fn () => $main->resume("fresh"));
echo $main->suspend(), "\n";

?>
--EXPECT--
bool(true)
resumed with: value
caught: thrown
Must call suspend() before calling resume()
Must call suspend() before calling throw()
Must not call suspend() from another fiber
bool(true)
LogicException: in queue
fresh
