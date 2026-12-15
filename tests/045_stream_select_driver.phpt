--TEST--
StreamSelectDriver works through the facade; AbstractDriver cannot be extended in userland
--EXTENSIONS--
kinetis_eventloop
--FILE--
<?php

use Kinetis\EventLoop;
use Kinetis\EventLoop\Driver\StreamSelectDriver;
use Kinetis\EventLoop\Internal\AbstractDriver;

EventLoop::setDriver(new StreamSelectDriver());

[$a, $b] = stream_socket_pair(STREAM_PF_UNIX, STREAM_SOCK_STREAM, STREAM_IPPROTO_IP);
fwrite($b, "ping");
EventLoop::onReadable($a, function (string $id, $stream) {
    echo "read: ", fread($stream, 4), "\n";
    EventLoop::cancel($id);
});
EventLoop::delay(0.001, function () {
    echo "timer\n";
});
EventLoop::run();

var_dump(EventLoop::getDriver()->getHandle());
var_dump(get_parent_class(EventLoop::getDriver()));

try {
    serialize(EventLoop::getDriver());
} catch (Error $e) {
    echo $e->getMessage(), "\n";
}

try {
    // getHandle() is abstract (Driver's), as in revolt/event-loop.
    new class extends AbstractDriver {
        public function getHandle(): mixed { return null; }
    };
} catch (Error $e) {
    echo $e->getMessage(), "\n";
}

?>
--EXPECT--
read: ping
timer
NULL
string(41) "Kinetis\EventLoop\Internal\AbstractDriver"
Kinetis\EventLoop\Internal\AbstractDriver does not support serialization
Kinetis\EventLoop\Internal\AbstractDriver cannot be extended outside of the kinetis_eventloop extension
