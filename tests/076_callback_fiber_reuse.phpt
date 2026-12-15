--TEST--
Loop: a callback fiber lost to an awaiting closure ends once it returns; reusing it is not observable
--EXTENSIONS--
kinetis_eventloop
--FILE--
<?php
use Kinetis\EventLoop;
use Kinetis\EventLoop\FiberLocal;

// amphp/amp 3's async(): a queued closure that awaits runs in the callback fiber and keeps it.
function async(Closure $task): void
{
    EventLoop::queue($task);
}

function await(): mixed
{
    $s = EventLoop::getSuspension();
    EventLoop::defer(static fn () => $s->resume(spl_object_id($s)));
    return $s->suspend();
}

// 1. A lost fiber PHP code keeps is terminated once its closure returns (Revolt 1.1.0), and
//    the closures after it never run in it again.
$kept = [];
for ($i = 0; $i < 4; $i++) {
    async(static function () use (&$kept): void {
        $kept[] = Fiber::getCurrent();
        await();
    });
}
EventLoop::run();
echo "kept: ", count($kept), " fibers, ", count(array_unique(array_map('spl_object_id', $kept))), " distinct, terminated: ",
    implode(',', array_map(static fn (Fiber $f) => var_export($f->isTerminated(), true), $kept)), "\n";
$kept = [];

// 2. A lost fiber only weakly referenced is freed when the loop drops it.
$refs = [];
for ($i = 0; $i < 3; $i++) {
    async(static function () use (&$refs): void {
        $refs[] = WeakReference::create(Fiber::getCurrent());
        await();
    });
}
EventLoop::run();
echo "weak: ", implode(',', array_map(static fn (WeakReference $r) => $r->get() === null ? 'freed' : 'alive', $refs)), "\n";

// 3. Many awaiting closures one after the other, nothing kept: each sees a callback fiber of
//    its own while it waits, a new suspension, and no fiber-local value of an earlier one.
$local = new FiberLocal(static fn () => 'initial');
$seen = [];
$suspensions = [];
$n = 0;
$next = static function () use (&$next, &$n, &$seen, &$suspensions, $local): void {
    $local->set('set by ' . $n);
    $seen[] = $local->get();
    $f = spl_object_id(Fiber::getCurrent());
    $s = EventLoop::getSuspension();
    $suspensions[spl_object_id($s)] = true;
    unset($s);
    await();
    if (spl_object_id(Fiber::getCurrent()) !== $f) {
        echo "resumed in another fiber\n";
    }
    if (++$n < 200) {
        async($next);
    }
};
EventLoop::queue(static function () use ($local, &$seen): void {
    $seen[] = 'first: ' . $local->get();
});
async($next);
EventLoop::run();
$next = null;
echo "chain: ", $n, " closures, first ", $seen[0], ", then ", $seen[1], " ... ", $seen[200], "\n";

EventLoop::queue(static function () use ($local): void {
    echo "after the chain: ", $local->get(), "\n";
});
EventLoop::run();

// 4. 64 chains in flight, with a fiber.stack_size change halfway: all complete.
$done = 0;
$task = static function () use (&$task, &$done): void {
    await();
    if (++$done === 640) {
        ini_set('fiber.stack_size', '1M');
    }
    if ($done <= 1280 - 64) {
        async($task);
    }
};
for ($i = 0; $i < 64; $i++) {
    async($task);
}
EventLoop::run();
$task = null;
echo "concurrent: ", $done, "\n";

// 5. A driver holding the fibers it reuses is collected once dropped.
$driver = new EventLoop\Driver\StreamSelectDriver();
$previous = EventLoop::getDriver();
EventLoop::setDriver($driver);
$ref = WeakReference::create($driver);
unset($driver);
for ($i = 0; $i < 8; $i++) {
    async(static fn () => await());
}
EventLoop::run();
EventLoop::setDriver($previous);
unset($previous);
gc_collect_cycles();
echo "driver: ", $ref->get() === null ? 'collected' : 'alive', "\n";
?>
--EXPECT--
kept: 4 fibers, 4 distinct, terminated: true,true,true,true
weak: freed,freed,freed
chain: 200 closures, first first: initial, then set by 0 ... set by 199
after the chain: initial
concurrent: 1280
driver: collected
