--TEST--
Loop: callbacks and microtasks run in a fiber, a new callback fiber replaces one that suspends
--EXTENSIONS--
kinetis_eventloop
--FILE--
<?php
use Kinetis\EventLoop;

$fibers = [];
$note = function (string $what) use (&$fibers) {
    $f = Fiber::getCurrent();
    echo $what, ": in fiber ", var_export($f !== null, true), ", running ", var_export(EventLoop::getDriver()->isRunning(), true), "\n";
    return $f;
};

echo "before run: running ", var_export(EventLoop::getDriver()->isRunning(), true), ", fiber ", var_export(Fiber::getCurrent() !== null, true), "\n";

EventLoop::queue(function () use ($note) { $note('microtask'); });
EventLoop::defer(function () use ($note, &$fibers) { $fibers['a'] = $note('defer a'); });
EventLoop::delay(0, function () use ($note) { $note('delay'); });
[$r, $w] = stream_socket_pair(STREAM_PF_UNIX, STREAM_SOCK_STREAM, STREAM_IPPROTO_IP);
fwrite($w, 'x');
EventLoop::onReadable($r, function ($id) use ($note) { $note('readable'); EventLoop::cancel($id); });

// A callback that suspends: the callbacks after it run in a new callback fiber.
EventLoop::defer(function () use ($note, &$fibers) {
    $fibers['b'] = $note('defer b (suspends)');
    $s = EventLoop::getSuspension();
    EventLoop::delay(0.01, fn () => $s->resume('later'));
    $v = $s->suspend();
    echo "defer b resumed with ", $v, ", same fiber ", var_export(Fiber::getCurrent() === $fibers['b'], true), "\n";
});
EventLoop::defer(function () use ($note, &$fibers) {
    $fibers['c'] = $note('defer c');
    echo "a and b share a fiber: ", var_export($fibers['a'] === $fibers['b'], true), "\n";
    echo "c runs in a new fiber: ", var_export($fibers['c'] !== $fibers['b'], true), "\n";
});

EventLoop::run();
echo "after run: running ", var_export(EventLoop::getDriver()->isRunning(), true), "\n";
?>
--EXPECT--
before run: running false, fiber false
microtask: in fiber true, running true
defer a: in fiber true, running true
defer b (suspends): in fiber true, running true
defer c: in fiber true, running true
a and b share a fiber: true
c runs in a new fiber: true
readable: in fiber true, running true
delay: in fiber true, running true
defer b resumed with later, same fiber true
after run: running false
