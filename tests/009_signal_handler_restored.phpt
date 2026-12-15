--TEST--
onSignal(): once an active signal callback is cancelled, the handler installed before it gets the signal again
--EXTENSIONS--
kinetis_eventloop
pcntl
posix
--FILE--
<?php

use Kinetis\EventLoop;

pcntl_async_signals(false);
pcntl_signal(SIGUSR2, function (int $signal) {
    echo "pcntl handler installed first: ", $signal === SIGUSR2 ? 'SIGUSR2' : $signal, "\n";
});

$watcher = EventLoop::onSignal(SIGUSR2, function () {
    echo "event loop callback (should not run)\n";
});

// The callback becomes active in the first tick; cancel it two ticks later.
$ticks = 0;
EventLoop::repeat(0, function (string $self) use ($watcher, &$ticks) {
    if (++$ticks === 3) {
        EventLoop::cancel($watcher);
        EventLoop::cancel($self);
    }
});
EventLoop::run();
echo "loop finished after $ticks ticks\n";

posix_kill(posix_getpid(), SIGUSR2);
pcntl_signal_dispatch();

?>
--EXPECT--
loop finished after 3 ticks
pcntl handler installed first: SIGUSR2
