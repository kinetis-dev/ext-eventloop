--TEST--
A burst of callbacks or microtasks in one tick does not keep the queues' memory
--DESCRIPTION--
revolt/event-loop's testNoMemoryLeak tests register 2000 callbacks twice and
allow less than 8000 bytes of growth between the runs: a run in which more of
them become due in the same tick must not keep a larger queue.
--EXTENSIONS--
kinetis_eventloop
--FILE--
<?php

use Kinetis\EventLoop;

// Warm-up: as many callbacks, but few per tick (the callback table grows).
for ($i = 0; $i < 1000; $i++) {
    EventLoop::delay($i * 0.0001, static function (): void {});
}
EventLoop::run();
gc_collect_cycles();
$base = memory_get_usage();

for ($i = 0; $i < 1000; $i++) {
    EventLoop::defer(static function (): void {});
}
EventLoop::run();
gc_collect_cycles();
$growth = memory_get_usage() - $base;
echo "callbacks: ", $growth < 4000 ? "ok" : "kept $growth bytes", "\n";

$base = memory_get_usage();
EventLoop::defer(static function (): void {
    for ($i = 0; $i < 1000; $i++) {
        EventLoop::queue(static function (): void {});
    }
});
EventLoop::run();
gc_collect_cycles();
$growth = memory_get_usage() - $base;
echo "microtasks: ", $growth < 4000 ? "ok" : "kept $growth bytes", "\n";
?>
--EXPECT--
callbacks: ok
microtasks: ok
