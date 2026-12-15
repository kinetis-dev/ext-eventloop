--TEST--
onReadable()/onWritable(): data arriving and room to write wake the callbacks, which may cancel each other within one dispatch
--EXTENSIONS--
kinetis_eventloop
--FILE--
<?php

use Kinetis\EventLoop;

[$left, $right] = stream_socket_pair(STREAM_PF_UNIX, STREAM_SOCK_STREAM, STREAM_IPPROTO_IP);
stream_set_blocking($left, false);
stream_set_blocking($right, false);

echo "-- readable once the peer writes\n";
$reader = EventLoop::onReadable($right, function (string $self, $stream) use ($right, &$reader) {
    printf("readable (same id: %s, same stream: %s): %s\n", json_encode($self === $reader), json_encode($stream === $right), fread($stream, 64));
    EventLoop::cancel($self);
});
EventLoop::delay(0.001, function () use ($left) {
    fwrite($left, 'ping over the pair');
});
EventLoop::run();

echo "-- writable straight away\n";
EventLoop::onWritable($left, function (string $self, $stream) {
    fwrite($stream, 'pong');
    echo "writable, wrote 4 bytes\n";
    EventLoop::cancel($self);
});
EventLoop::run();
echo 'the peer reads: ', fread($right, 64), "\n";

echo "-- both ready in the same dispatch, whichever runs first cancels both\n";
fwrite($left, 'pending');
$ids = [];
$calls = 0;
$both = function (string $self, $stream) use (&$ids, &$calls, $right) {
    $calls++;
    if ($stream === $right) {
        fread($right, 64);
    }
    array_map(EventLoop::cancel(...), $ids);
    EventLoop::getDriver()->stop();
};
$ids[] = EventLoop::onReadable($right, $both);
$ids[] = EventLoop::onWritable($left, $both);
EventLoop::run();
printf("callbacks run: %d, still registered: %d\n", $calls, count(EventLoop::getIdentifiers()));

fclose($left);
fclose($right);

?>
--EXPECT--
-- readable once the peer writes
readable (same id: true, same stream: true): ping over the pair
-- writable straight away
writable, wrote 4 bytes
the peer reads: pong
-- both ready in the same dispatch, whichever runs first cancels both
callbacks run: 1, still registered: 0
