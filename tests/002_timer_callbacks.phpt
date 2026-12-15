--TEST--
delay() and repeat(): firing, ordering against defer(), cancellation from inside a timer, and the values accepted or rejected
--EXTENSIONS--
kinetis_eventloop
--FILE--
<?php

use Kinetis\EventLoop;
use Kinetis\EventLoop\InvalidCallbackError;

function known(string $id): string
{
    try {
        EventLoop::isEnabled($id);
        return 'known';
    } catch (InvalidCallbackError) {
        return 'unknown';
    }
}

echo "-- a delay does not fire early\n";
$armed = hrtime(true);
EventLoop::delay(0.03, function () use ($armed) {
    $waited = (hrtime(true) - $armed) / 1e9;
    echo 'fired after at least 25 ms: ', $waited >= 0.025 ? 'yes' : "no ($waited)", "\n";
});
EventLoop::run();

echo "-- a zero delay still waits for the deferred callbacks of the tick\n";
$log = [];
EventLoop::delay(0, function () use (&$log) { $log[] = 'timer'; });
EventLoop::defer(function () use (&$log) { $log[] = 'deferred'; });
EventLoop::run();
echo implode(' then ', $log), "\n";

echo "-- repeat() fires until its callback cancels itself\n";
$rounds = 0;
$ticker = EventLoop::repeat(0.002, function (string $self) use (&$rounds, &$ticker) {
    $rounds++;
    echo "round $rounds", $self === $ticker ? '' : ' (wrong id)', "\n";
    if ($rounds === 4) {
        EventLoop::cancel($self);
    }
});
EventLoop::run();
echo "rounds: $rounds, ticker ", known($ticker), "\n";

echo "-- a delay cancelling itself while it runs\n";
$once = EventLoop::delay(0, function (string $self) {
    EventLoop::cancel($self);
    echo "cancelled myself, still running\n";
});
EventLoop::run();
echo 'once ', known($once), "\n";

echo "-- a due timer cancelled by the timer before it never runs\n";
$late = EventLoop::delay(0.004, function () { echo "late timer ran\n"; });
EventLoop::delay(0, function () use ($late) {
    echo "early timer cancels the late one\n";
    EventLoop::cancel($late);
});
usleep(20000); // both timers are due when the loop starts
EventLoop::run();
echo 'late ', known($late), "\n";

echo "-- rejected values register nothing\n";
foreach ([['delay', -0.25], ['repeat', -3], ['delay', NAN], ['repeat', NAN]] as [$method, $value]) {
    try {
        EventLoop::$method($value, function () { echo "never\n"; });
    } catch (\Error $e) {
        printf("%s(%s): %s: %s\n", $method, var_export($value, true), $e::class, $e->getMessage());
    }
}
var_dump(EventLoop::getIdentifiers());

echo "-- infinite and huge values are accepted and do not stall shorter timers\n";
$far = [
    EventLoop::delay(INF, function () { echo "never\n"; }),
    EventLoop::repeat(INF, function () { echo "never\n"; }),
    EventLoop::delay(PHP_FLOAT_MAX, function () { echo "never\n"; }),
    EventLoop::repeat(PHP_INT_MAX, function () { echo "never\n"; }),
];
$began = hrtime(true);
EventLoop::delay(0.005, function () use ($far) {
    echo "short timer fired\n";
    array_map(EventLoop::cancel(...), $far);
});
EventLoop::run();
echo 'within a second: ', (hrtime(true) - $began) / 1e9 < 1 ? 'yes' : 'no', "\n";

?>
--EXPECT--
-- a delay does not fire early
fired after at least 25 ms: yes
-- a zero delay still waits for the deferred callbacks of the tick
deferred then timer
-- repeat() fires until its callback cancels itself
round 1
round 2
round 3
round 4
rounds: 4, ticker unknown
-- a delay cancelling itself while it runs
cancelled myself, still running
once unknown
-- a due timer cancelled by the timer before it never runs
early timer cancels the late one
late unknown
-- rejected values register nothing
delay(-0.25): Error: Delay must be greater than or equal to zero
repeat(-3): Error: Interval must be greater than or equal to zero
delay(NAN): Error: Delay must be greater than or equal to zero
repeat(NAN): Error: Interval must be greater than or equal to zero
array(0) {
}
-- infinite and huge values are accepted and do not stall shorter timers
short timer fired
within a second: yes
