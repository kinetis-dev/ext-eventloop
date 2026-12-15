--TEST--
Internal objects cannot be (un)serialized into a broken state
--EXTENSIONS--
kinetis_eventloop
--FILE--
<?php

use Kinetis\EventLoop;

foreach (['Kinetis\EventLoop\Internal\DriverSuspension', 'Kinetis\EventLoop\Internal\CallbackFiber'] as $class) {
    try {
        unserialize(sprintf('O:%d:"%s":0:{}', strlen($class), $class));
    } catch (Exception $e) {
        echo $e->getMessage(), "\n";
    }
}

try {
    serialize(EventLoop::getSuspension());
} catch (Exception $e) {
    echo $e->getMessage(), "\n";
}

foreach (['Kinetis\EventLoop\Driver\NativeDriver', 'Kinetis\EventLoop\Driver\StreamSelectDriver'] as $class) {
    try {
        unserialize(sprintf('O:%d:"%s":0:{}', strlen($class), $class));
    } catch (Error $e) {
        echo $e->getMessage(), "\n";
    }
}

$class = 'Kinetis\EventLoop\Driver\TracingDriver';
$tracing = unserialize(sprintf('O:%d:"%s":0:{}', strlen($class), $class));
try {
    $tracing->defer(function () {});
} catch (Error $e) {
    echo $e->getMessage(), "\n";
}

?>
--EXPECT--
Unserialization of 'Kinetis\EventLoop\Internal\DriverSuspension' is not allowed
Unserialization of 'Kinetis\EventLoop\Internal\CallbackFiber' is not allowed
Serialization of 'Kinetis\EventLoop\Internal\DriverSuspension' is not allowed
Kinetis\EventLoop\Internal\AbstractDriver does not support deserialization
Kinetis\EventLoop\Internal\AbstractDriver does not support deserialization
Kinetis\EventLoop\Driver\TracingDriver has not been constructed
