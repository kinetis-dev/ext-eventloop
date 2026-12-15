--TEST--
Suspension: freed and collected while its resume is queued; cycles through a suspension are collected
--EXTENSIONS--
kinetis_eventloop
--FILE--
<?php

use Kinetis\EventLoop;

// The queued resume holds the fiber and the value, not the suspension.
$ref = null;
EventLoop::queue(function () use (&$ref) {
    $suspension = EventLoop::getSuspension();
    $ref = WeakReference::create($suspension);
    EventLoop::queue(function () use ($suspension) {
        $suspension->resume(new ArrayObject([42]));
    });
    unset($suspension);
    $value = EventLoop::getSuspension()->suspend();
    echo "resumed with ", $value[0], "\n";
});

EventLoop::defer(function () use (&$ref) {
    gc_collect_cycles();
    var_dump($ref->get());
});
EventLoop::run();

// A garbage cycle fiber -> closure -> suspension -> fiber, while suspended, is
// collected by gc_collect_cycles() (Revolt's testFiberDestroyedWhileSuspended).
class Marker
{
    public function __destruct()
    {
        echo "marker destroyed\n";
    }
}

$fiberRef = null;
$suspensionRef = null;
(function () use (&$fiberRef, &$suspensionRef) {
    $fiber = new Fiber(function () use (&$fiber, &$suspensionRef) {
        $marker = new Marker();
        $suspension = EventLoop::getSuspension();
        $suspensionRef = WeakReference::create($suspension);
        try {
            $suspension->suspend();
        } finally {
            echo "fiber unwound\n";
        }
    });
    $fiberRef = WeakReference::create($fiber);
    $fiber->start();
})();

echo "collecting\n";
gc_collect_cycles();
var_dump($fiberRef->get(), $suspensionRef->get());

// A suspension referencing itself through its fiber's frames is collected too.
$suspensionRef = null;
(function () use (&$suspensionRef) {
    $fiber = new Fiber(function () use (&$suspensionRef) {
        $suspension = EventLoop::getSuspension();
        $suspensionRef = WeakReference::create($suspension);
        $self = [$suspension];
        $suspension->suspend();
    });
    $fiber->start();
})();
gc_collect_cycles();
var_dump($suspensionRef->get());
echo "done\n";

?>
--EXPECT--
resumed with 42
NULL
collecting
fiber unwound
marker destroyed
NULL
NULL
NULL
done
