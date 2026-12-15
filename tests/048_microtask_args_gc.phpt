--TEST--
Microtask arguments are handed over to the callee and stay consistent for the cycle collector
--EXTENSIONS--
kinetis_eventloop
--FILE--
<?php

use Kinetis\EventLoop;

final class Noisy
{
    public function __construct(private string $name) {}

    public function __destruct()
    {
        echo "destroyed {$this->name}\n";
    }
}

// The callee drops the argument: it is destroyed immediately.
EventLoop::queue(function (object $object): void {
    echo "1\n";
    unset($object);
    echo "3\n";
}, new Noisy("2"));

// Collecting cycles while the arguments are in use must not corrupt them.
$cycle = new stdClass;
$cycle->self = $cycle;
EventLoop::queue(function (object $a, array $b, string $c) {
    gc_collect_cycles();
    var_dump($a->self === $a, $b, $c);
}, $cycle, [new Noisy("array")], str_repeat("x", 3));
unset($cycle);

// Suspending in a microtask keeps its arguments alive until it resumes.
EventLoop::queue(function (Noisy $noisy) {
    $suspension = EventLoop::getSuspension();
    EventLoop::delay(0.001, $suspension->resume(...));
    $suspension->suspend();
    gc_collect_cycles();
    echo "resumed\n";
}, new Noisy("suspended"));

// Internal callables receive copies.
$fiber = new Fiber(function (string $value) {
    echo "fiber got $value\n";
});
EventLoop::queue($fiber->start(...), "value");

EventLoop::run();
echo "done\n";

?>
--EXPECTF--
1
destroyed 2
3
bool(true)
array(1) {
  [0]=>
  object(Noisy)#%d (1) {
    ["name":"Noisy":private]=>
    string(5) "array"
  }
}
string(3) "xxx"
destroyed array
fiber got value
resumed
destroyed suspended
done
