--TEST--
Suspension: {main} resumed and thrown into from callbacks, microtasks and fibers
--EXTENSIONS--
kinetis_eventloop
--FILE--
<?php
use Kinetis\EventLoop;

$main = EventLoop::getSuspension();

// Resumed from a callback.
EventLoop::defer(fn () => $main->resume('from a callback'));
echo $main->suspend(), "\n";

// Resumed from a microtask.
EventLoop::queue(fn () => $main->resume('from a microtask'));
echo $main->suspend(), "\n";

// Resumed from another fiber, itself resumed by the loop.
EventLoop::queue(function () use ($main) {
    $s = EventLoop::getSuspension();
    EventLoop::delay(0.001, fn () => $s->resume());
    $s->suspend();
    $main->resume('from another fiber');
});
echo $main->suspend(), "\n";

// Resumed from a fiber started by {main} itself, before suspending.
$f = new Fiber(function () use ($main) {
    Fiber::suspend();
    $main->resume('from a fiber main started');
});
$f->start();
EventLoop::defer(fn () => $f->resume());
echo $main->suspend(), "\n";

// Thrown into from a callback, from a microtask.
EventLoop::defer(fn () => $main->throw(new RuntimeException('thrown from a callback')));
try { $main->suspend(); } catch (RuntimeException $e) { echo get_class($e), ": ", $e->getMessage(), "\n"; }
EventLoop::queue(fn () => $main->throw(new LogicException('thrown from a microtask')));
try { $main->suspend(); } catch (LogicException $e) { echo get_class($e), ": ", $e->getMessage(), "\n"; }

// The callbacks queued after the resuming one run when the loop goes on, in order.
EventLoop::defer(function () use ($main) { echo "1 resumes main\n"; $main->resume('first'); });
EventLoop::defer(function () { echo "2\n"; });
EventLoop::defer(function () { echo "3\n"; });
$v = $main->suspend();
echo "main got ", $v, "\n";
echo "running ", var_export(EventLoop::getDriver()->isRunning(), true), "\n";
EventLoop::defer(fn () => $main->resume('second'));
$v = $main->suspend();
echo "main got ", $v, "\n";
EventLoop::run();
echo "running ", var_export(EventLoop::getDriver()->isRunning(), true), "\n";

// Misuse.
try { $main->resume(); } catch (Error $e) { echo get_class($e), ": ", $e->getMessage(), "\n"; }
EventLoop::defer(function () use ($main) {
    $main->resume(1);
    try { $main->resume(2); } catch (Error $e) { echo get_class($e), ": ", $e->getMessage(), "\n"; }
});
echo $main->suspend(), "\n";
?>
--EXPECT--
from a callback
from a microtask
from another fiber
from a fiber main started
RuntimeException: thrown from a callback
LogicException: thrown from a microtask
1 resumes main
main got first
running true
2
3
main got second
running false
Error: Must call suspend() before calling resume()
Error: Must call suspend() before calling resume()
1
