--TEST--
TracingDriver records creation/cancellation traces and adds them to InvalidCallbackError
--EXTENSIONS--
kinetis_eventloop
--FILE--
<?php

use Kinetis\EventLoop;
use Kinetis\EventLoop\Driver\NativeDriver;
use Kinetis\EventLoop\Driver\TracingDriver;
use Kinetis\EventLoop\InvalidCallbackError;

$driver = new TracingDriver(new NativeDriver());
EventLoop::setDriver($driver);

$id = EventLoop::delay(10, function () {});
EventLoop::defer(function () {
    echo "defer ran\n";
});
EventLoop::unreference(EventLoop::repeat(1, function () {}));

$dump = $driver->dump();
echo strtok($dump, "\r\n"), "\n";
var_dump(str_contains($dump, "Callback identifier: $id"));
var_dump(str_contains($dump, "TracingDriver->delay()"));
var_dump(substr_count($dump, "Callback identifier:"));

EventLoop::cancel($id);

try {
    EventLoop::enable($id);
} catch (InvalidCallbackError $e) {
    var_dump($e->getCallbackId() === $id);
    var_dump(str_contains($e->getMessage(), "Creation trace: #0"));
    var_dump(str_contains($e->getMessage(), "Cancellation trace: #0"));
}

EventLoop::run();
var_dump(EventLoop::getIdentifiers() !== []);

?>
--EXPECT--
Enabled, referenced callbacks keeping the loop running: Callback identifier: a
bool(true)
bool(true)
int(2)
bool(true)
bool(true)
bool(true)
defer ran
bool(true)
