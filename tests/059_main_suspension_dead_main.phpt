--TEST--
Suspension: the loop ending without resuming {main}, the dead {main} suspension and its debug traces
--EXTENSIONS--
kinetis_eventloop
--FILE--
<?php
use Kinetis\EventLoop;

// A fiber left suspended: its trace is listed in the error.
$f = new Fiber(function () {
    $s = EventLoop::getSuspension();
    $s->suspend();
});
$f->start();

$main = EventLoop::getSuspension();
EventLoop::defer(function () { echo "callback ran\n"; });
try {
    $main->suspend();
} catch (Error $e) {
    echo get_class($e), ": ", $e->getMessage(), "\n";
}

// The dead {main} suspension.
try {
    $main->suspend();
} catch (Error $e) {
    echo get_class($e), ": ", $e->getMessage(), "\n";
}
$main->resume('ignored');
$main->throw(new Exception('ignored'));
echo "spurious resume/throw ignored\n";

// A new {main} suspension works.
$new = EventLoop::getSuspension();
var_dump($new !== $main);
EventLoop::defer(fn () => $new->resume('new main works'));
echo $new->suspend(), "\n";

// Unreferenced watcher: same error.
$id = EventLoop::unreference(EventLoop::delay(10, fn () => null));
try {
    $new->suspend();
} catch (Error $e) {
    echo get_class($e), ": ", substr($e->getMessage(), 0, 80), "\n";
}
EventLoop::cancel($id);
?>
--EXPECTF--
callback ran
Error: Event loop terminated without resuming the current suspension (the cause is either a fiber deadlock, or an incorrectly unreferenced/canceled watcher):

#0 %s:7 Kinetis\EventLoop\Internal\DriverSuspension->suspend()
#1 {closure:%s:5}()
Error: Suspension cannot be suspended after an uncaught exception is thrown from the event loop
spurious resume/throw ignored
bool(true)
new main works
Error: Event loop terminated without resuming the current suspension (the cause is eith
