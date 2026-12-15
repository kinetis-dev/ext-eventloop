--TEST--
queue(): microtasks get their arguments, run before deferred callbacks, and ones queued meanwhile run after those already queued
--EXTENSIONS--
kinetis_eventloop
--FILE--
<?php

use Kinetis\EventLoop;

EventLoop::defer(function (): void {
    echo "deferred callback\n";
});

EventLoop::queue(function (string $word, int $number, ?array $none = null) {
    echo "first microtask: $word $number ", json_encode($none), "\n";

    EventLoop::queue(function () {
        echo "microtask queued by the first one\n";
    });
}, 'answer', 42);

EventLoop::queue(function (...$arguments) {
    echo 'second microtask, ', count($arguments), " arguments\n";
});

EventLoop::queue(function (object $box) {
    echo "third microtask: {$box->label}\n";
}, (object) ['label' => 'boxed']);

EventLoop::run();

?>
--EXPECT--
first microtask: answer 42 null
second microtask, 0 arguments
third microtask: boxed
microtask queued by the first one
deferred callback
