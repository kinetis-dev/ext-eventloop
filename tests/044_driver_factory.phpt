--TEST--
DriverFactory honours KINETIS_EVENTLOOP_DRIVER and KINETIS_EVENTLOOP_DRIVER_DEBUG_TRACE
--EXTENSIONS--
kinetis_eventloop
--FILE--
<?php

use Kinetis\EventLoop\DriverFactory;

$factory = new DriverFactory();
var_dump(get_class($factory->create()));

putenv('KINETIS_EVENTLOOP_DRIVER=Kinetis\EventLoop\Driver\StreamSelectDriver');
var_dump(get_class($factory->create()));

putenv('KINETIS_EVENTLOOP_DRIVER_DEBUG_TRACE=1');
var_dump(get_class($factory->create()));
putenv('KINETIS_EVENTLOOP_DRIVER_DEBUG_TRACE');

foreach (['NoSuchDriver', 'stdClass', 'Kinetis\EventLoop\Driver\EvDriver'] as $class) {
    putenv("KINETIS_EVENTLOOP_DRIVER=$class");
    try {
        $factory->create();
    } catch (Error $e) {
        echo $e->getMessage(), "\n";
    }
}
putenv('KINETIS_EVENTLOOP_DRIVER');

foreach (['EvDriver', 'EventDriver', 'UvDriver', 'IoPollDriver'] as $class) {
    var_dump(("Kinetis\\EventLoop\\Driver\\$class")::isSupported());
}

?>
--EXPECT--
string(37) "Kinetis\EventLoop\Driver\NativeDriver"
string(43) "Kinetis\EventLoop\Driver\StreamSelectDriver"
string(38) "Kinetis\EventLoop\Driver\TracingDriver"
Driver 'NoSuchDriver' does not exist.
Driver 'stdClass' is not a subclass of 'Kinetis\EventLoop\Driver'.
Kinetis\EventLoop\Driver\EvDriver is not provided by the kinetis_eventloop extension; use Kinetis\EventLoop\Driver\NativeDriver or Kinetis\EventLoop\DriverFactory
bool(false)
bool(false)
bool(false)
bool(false)
