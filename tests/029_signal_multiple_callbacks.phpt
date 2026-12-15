--TEST--
Multiple callbacks for the same signal are all invoked, in registration order
--EXTENSIONS--
kinetis_eventloop
pcntl
posix
--FILE--
<?php

use Kinetis\EventLoop;

$first = EventLoop::onSignal(SIGUSR1, function (string $callbackId, int $signal) {
    echo "first $signal\n";
    EventLoop::cancel($callbackId);
});

$second = EventLoop::onSignal(SIGUSR1, function (string $callbackId, int $signal) {
    echo "second $signal\n";
    EventLoop::cancel($callbackId);
});

var_dump(EventLoop::isEnabled($first), EventLoop::isEnabled($second));

EventLoop::delay(0.01, function () {
    posix_kill(posix_getpid(), SIGUSR1);
});
EventLoop::run();
echo "done\n";

?>
--EXPECTF--
bool(true)
bool(true)
first %d
second %d
done
