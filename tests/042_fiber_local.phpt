--TEST--
FiberLocal stores values per fiber and is cleared after each callback
--EXTENSIONS--
kinetis_eventloop
--FILE--
<?php

use Kinetis\EventLoop;
use Kinetis\EventLoop\FiberLocal;

$local = new FiberLocal(fn () => "initial");

var_dump($local->get());
$local->set("main");
var_dump($local->get());

$fiber = new Fiber(function () use ($local) {
    var_dump($local->get());
    $local->set("fiber");
    Fiber::suspend();
    var_dump($local->get());
});
$fiber->start();
var_dump($local->get());
$fiber->resume();

$local->unset();
var_dump($local->get());

// Callbacks share the callback fiber, but FiberLocal is cleared after each callback.
EventLoop::defer(function () use ($local) {
    $local->set("callback");
    var_dump($local->get());
});
EventLoop::defer(function () use ($local) {
    var_dump($local->get());
});
EventLoop::run();

// FiberLocal::clear() clears the current fiber ({main}).
$local->set("before clear");
FiberLocal::clear();
var_dump($local->get());

// Initializer exceptions propagate and are retried.
$count = 0;
$failing = new FiberLocal(function () use (&$count) {
    if (++$count === 1) {
        throw new RuntimeException("init failed");
    }
    return $count;
});
try {
    $failing->get();
} catch (RuntimeException $e) {
    echo $e->getMessage(), "\n";
}
var_dump($failing->get());

$null = new FiberLocal(fn () => null);
var_dump($null->get());

var_dump((new ReflectionClass(FiberLocal::class))->isInternal());

?>
--EXPECT--
string(7) "initial"
string(4) "main"
string(7) "initial"
string(4) "main"
string(5) "fiber"
string(7) "initial"
string(8) "callback"
string(7) "initial"
string(7) "initial"
init failed
int(2)
NULL
bool(true)
