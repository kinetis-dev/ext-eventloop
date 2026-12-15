--TEST--
Loop: stop(), isRunning(), swapping the driver and two drivers
--EXTENSIONS--
kinetis_eventloop
--FILE--
<?php
use Kinetis\EventLoop;

// stop(): the loop ends after the current tick; run() resumes the rest.
EventLoop::defer(function () { echo "1 stops\n"; EventLoop::getDriver()->stop(); });
EventLoop::defer(function () { echo "2 same tick\n"; });
EventLoop::defer(function () {
    EventLoop::defer(function () { echo "4 next tick\n"; });
    echo "3 same tick\n";
});
EventLoop::run();
echo "stopped, running ", var_export(EventLoop::getDriver()->isRunning(), true), "\n";
EventLoop::run();
echo "second run done\n";

// stop() while {main} waits: the suspension is never resumed.
$main = EventLoop::getSuspension();
EventLoop::defer(function () { EventLoop::getDriver()->stop(); });
EventLoop::delay(0.001, fn () => $main->resume('never'));
try {
    $main->suspend();
} catch (Error $e) {
    echo get_class($e), ": ", substr($e->getMessage(), 0, 70), "\n";
}
EventLoop::run();

// Swapping the driver.
$old = EventLoop::getDriver();
EventLoop::defer(function () {
    try {
        EventLoop::setDriver(new Kinetis\EventLoop\Driver\StreamSelectDriver());
    } catch (Error $e) {
        echo get_class($e), ": ", $e->getMessage(), "\n";
    }
});
EventLoop::run();

$new = new Kinetis\EventLoop\Driver\StreamSelectDriver();
EventLoop::setDriver($new);
var_dump(EventLoop::getDriver() === $new);
EventLoop::defer(function () use ($new) { echo "on the new driver: ", var_export(EventLoop::getDriver()->isRunning() && $new->isRunning(), true), "\n"; });
EventLoop::run();

// Two drivers: one loop each.
EventLoop::setDriver($old);
$old->defer(function () use ($new) {
    echo "old loop runs, new running ", var_export($new->isRunning(), true), "\n";
    try {
        $new->run();
    } catch (Error $e) {
        echo get_class($e), ": ", $e->getMessage(), "\n";
    }
});
$old->run();
$new->defer(function () { echo "new loop runs its own callbacks\n"; });
$new->run();
?>
--EXPECT--
1 stops
2 same tick
3 same tick
stopped, running false
4 next tick
second run done
Error: Event loop terminated without resuming the current suspension (the cau
Error: Can't swap the event loop driver while the driver is running
bool(true)
on the new driver: true
old loop runs, new running false
Error: Can't call Kinetis\EventLoop\Internal\AbstractDriver::run() within a fiber (i.e., outside of {main})
new loop runs its own callbacks
