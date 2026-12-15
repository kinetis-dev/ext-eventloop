--TEST--
The driver: getDriver() gives the native driver; run() returns when nothing referenced is left, refuses to nest, and stops on Driver::stop()
--EXTENSIONS--
kinetis_eventloop
--FILE--
<?php

use Kinetis\EventLoop;
use Kinetis\EventLoop\Driver;
use Kinetis\EventLoop\Driver\NativeDriver;

echo "-- the default driver\n";
$driver = EventLoop::getDriver();
printf(
    "Driver: %s, NativeDriver: %s, same object twice: %s, internal class: %s\n",
    json_encode($driver instanceof Driver),
    json_encode($driver instanceof NativeDriver),
    json_encode(EventLoop::getDriver() === $driver),
    json_encode((new ReflectionClass($driver))->isInternal()),
);
printf("known backend: %s, handle: %s, supported: %s\n",
    json_encode(in_array($driver->getBackend(), ['epoll', 'kqueue', 'poll', 'select'], true)),
    var_export($driver->getHandle(), true),
    json_encode(NativeDriver::isSupported()),
);

echo "-- run() with nothing to do, or only unreferenced callbacks\n";
EventLoop::run();
echo "empty loop: returned\n";
$background = EventLoop::repeat(0.001, function () { echo "unreferenced callback ran\n"; });
EventLoop::unreference($background);
EventLoop::run();
echo "unreferenced only: returned\n";
EventLoop::cancel($background);

echo "-- run() inside run()\n";
EventLoop::defer(function () {
    try {
        EventLoop::run();
        echo "nested run() returned\n";
    } catch (\Error $e) {
        echo 'nested run(): ', $e->getMessage(), "\n";
    }
});
EventLoop::run();
echo "outer run() returned\n";

echo "-- isRunning() and stop()\n";
echo 'before run(): ', json_encode($driver->isRunning()), "\n";
$laps = 0;
EventLoop::repeat(0.001, function () use ($driver, &$laps) {
    $laps++;
    echo "lap $laps, running: ", json_encode($driver->isRunning()), "\n";
    if ($laps === 3) {
        $driver->stop();
    }
});
EventLoop::run();
echo 'after stop(): ', json_encode($driver->isRunning()), ", laps: $laps\n";
foreach (EventLoop::getIdentifiers() as $id) {
    EventLoop::cancel($id);
}

// Like revolt/event-loop, the facade itself has neither stop() nor isRunning().
var_dump(method_exists(EventLoop::class, 'stop'), method_exists(EventLoop::class, 'isRunning'));

?>
--EXPECT--
-- the default driver
Driver: true, NativeDriver: true, same object twice: true, internal class: true
known backend: true, handle: NULL, supported: true
-- run() with nothing to do, or only unreferenced callbacks
empty loop: returned
unreferenced only: returned
-- run() inside run()
nested run(): The event loop is already running
outer run() returned
-- isRunning() and stop()
before run(): false
lap 1, running: true
lap 2, running: true
lap 3, running: true
after stop(): false, laps: 3
bool(false)
bool(false)
