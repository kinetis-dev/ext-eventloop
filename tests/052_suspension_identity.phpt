--TEST--
Suspension: the same fiber gets the same suspension object while it is referenced
--EXTENSIONS--
kinetis_eventloop
--FILE--
<?php

use Kinetis\EventLoop;

// {main}
$a = EventLoop::getSuspension();
var_dump($a === EventLoop::getSuspension());

// A fiber: same object while referenced, another one for another fiber.
$fiberSuspensions = [];
$fiber = new Fiber(function () use (&$fiberSuspensions, $a) {
    $s1 = EventLoop::getSuspension();
    $s2 = EventLoop::getSuspension();
    var_dump($s1 === $s2, $s1 !== $a);
    $fiberSuspensions[] = $s1;

    // Released: the next call makes a new suspension for the same fiber.
    $ref = WeakReference::create($s1);
    unset($s1, $s2);
    array_pop($fiberSuspensions);
    var_dump($ref->get());
    $s3 = EventLoop::getSuspension();
    var_dump($s3 instanceof Kinetis\EventLoop\Suspension);

    // The new one works.
    EventLoop::defer(fn () => $s3->resume('again'));
    echo $s3->suspend(), "\n";
});
$fiber->start();

$other = new Fiber(function () use ($a) {
    $s = EventLoop::getSuspension();
    var_dump($s !== $a);
});
$other->start();

EventLoop::run();

// The {main} suspension is still the same one.
var_dump($a === EventLoop::getSuspension());

// Suspensions of freed fibers are not handed out again.
$refs = [];
for ($i = 0; $i < 3; $i++) {
    $f = new Fiber(function () use (&$refs) {
        $refs[] = WeakReference::create(EventLoop::getSuspension());
    });
    $f->start();
    unset($f);
}
var_dump(array_map(fn ($r) => $r->get(), $refs));

?>
--EXPECT--
bool(true)
bool(true)
bool(true)
NULL
bool(true)
bool(true)
again
bool(true)
array(3) {
  [0]=>
  NULL
  [1]=>
  NULL
  [2]=>
  NULL
}
