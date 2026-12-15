--TEST--
Suspension: the interface and its closed implementation, suspending a fiber, and {main} suspensions resumed, deadlocked and replaced
--EXTENSIONS--
kinetis_eventloop
--FILE--
<?php

use Kinetis\EventLoop;
use Kinetis\EventLoop\Internal\DriverSuspension;
use Kinetis\EventLoop\Suspension;

echo "-- types\n";
$main = EventLoop::getSuspension();
var_dump(interface_exists(Suspension::class), $main instanceof Suspension, $main::class);
foreach ([Suspension::class, DriverSuspension::class] as $class) {
    try {
        new $class();
    } catch (\Error $e) {
        echo "new $class: ", $e->getMessage(), "\n";
    }
}

echo "-- inside a fiber, suspend() suspends that fiber\n";
$worker = new Fiber(function () {
    $mine = EventLoop::getSuspension();
    echo "worker: suspending\n";
    $value = $mine->suspend();
    echo "worker: resumed with $value\n";
    return 'worker done';
});
$worker->start();
echo "main: worker is suspended: ", json_encode($worker->isSuspended()), "\n";
$worker->resume('a direct Fiber::resume() value');
echo "main: ", $worker->getReturn(), "\n";

echo "-- on {main}, suspend() runs the loop until resumed\n";
EventLoop::delay(0.002, function () use ($main) {
    $main->resume('value from a timer');
});
var_dump($main->suspend());
var_dump(EventLoop::getSuspension() === $main);

echo "-- nothing left to resume it\n";
try {
    $main->suspend();
} catch (\Error $e) {
    echo $e::class, ': ', $e->getMessage(), "\n";
}
try {
    $main->suspend();
} catch (\Error $e) {
    echo $e::class, ': ', $e->getMessage(), "\n";
}

echo "-- a fresh {main} suspension works again\n";
$fresh = EventLoop::getSuspension();
EventLoop::queue($fresh->resume(...), ['resumed', 'by', 'a microtask']);
echo implode(' ', $fresh->suspend()), "\n";

?>
--EXPECT--
-- types
bool(true)
bool(true)
string(43) "Kinetis\EventLoop\Internal\DriverSuspension"
new Kinetis\EventLoop\Suspension: Cannot instantiate interface Kinetis\EventLoop\Suspension
new Kinetis\EventLoop\Internal\DriverSuspension: Cannot directly construct Kinetis\EventLoop\Internal\DriverSuspension, use Kinetis\EventLoop::getSuspension()
-- inside a fiber, suspend() suspends that fiber
worker: suspending
main: worker is suspended: true
worker: resumed with a direct Fiber::resume() value
main: worker done
-- on {main}, suspend() runs the loop until resumed
string(18) "value from a timer"
bool(true)
-- nothing left to resume it
Error: Event loop terminated without resuming the current suspension (the cause is either a fiber deadlock, or an incorrectly unreferenced/canceled watcher):
Error: Suspension cannot be suspended after an uncaught exception is thrown from the event loop
-- a fresh {main} suspension works again
resumed by a microtask
