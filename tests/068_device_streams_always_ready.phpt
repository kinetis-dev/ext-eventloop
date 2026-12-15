--TEST--
Device streams such as /dev/null are always readable and writable, as stream_select() reports them
--DESCRIPTION--
Pollers may refuse character devices (epoll: EPERM; macOS poll(): POLLNVAL on
an open descriptor): their callbacks must still run, on every backend.
--EXTENSIONS--
kinetis_eventloop
--SKIPIF--
<?php
if (!is_readable('/dev/null') || !is_writable('/dev/null')) die('skip /dev/null required');
?>
--FILE--
<?php

use Kinetis\EventLoop;

$read = fopen('/dev/null', 'r');
$write = fopen('/dev/null', 'w');

$r = [$read];
$w = [$write];
$e = null;
var_dump(stream_select($r, $w, $e, 0));

EventLoop::onReadable($read, function (string $id, $stream): void {
    echo "readable: ", var_export(fread($stream, 8), true), "\n";
    EventLoop::cancel($id);
});
EventLoop::onWritable($write, function (string $id, $stream): void {
    echo "writable: ", fwrite($stream, "x"), "\n";
    EventLoop::cancel($id);
});
// Fails the test instead of hanging if a callback never runs.
$timeout = EventLoop::delay(5, function (): void {
    echo "timed out\n";
    exit(1);
});
EventLoop::unreference($timeout);

EventLoop::run();
echo "done\n";
?>
--EXPECT--
int(2)
readable: ''
writable: 1
done
