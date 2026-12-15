--TEST--
Loop: the script ends while the loop is interrupted, with a suspended callback and fiber
--EXTENSIONS--
kinetis_eventloop
--FILE--
<?php
use Kinetis\EventLoop;

class Noisy { public function __construct(public string $name) {} public function __destruct() { echo "destroyed {$this->name}\n"; } }

// The script ends while the loop is interrupted: {main} was resumed by a
// callback, later callbacks are pending, a callback and a fiber are suspended.
$main = EventLoop::getSuspension();
EventLoop::defer(function () {
    $n = new Noisy('in a suspended callback');
    EventLoop::getSuspension()->suspend();
});
EventLoop::defer(function () use ($main) { $main->resume('resumed'); });
EventLoop::defer(function () { echo "never\n"; });
EventLoop::repeat(1, function () { echo "never either\n"; });

$f = new Fiber(function () {
    $n = new Noisy('in a suspended fiber');
    EventLoop::getSuspension()->suspend();
});
$f->start();

echo $main->suspend(), ", running ", var_export(EventLoop::getDriver()->isRunning(), true), "\n";
echo "end of script\n";
?>
--EXPECT--
resumed, running true
end of script
destroyed in a suspended callback
destroyed in a suspended fiber
