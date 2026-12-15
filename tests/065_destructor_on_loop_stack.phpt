--TEST--
Loop: a destructor the loop runs outside of callbacks runs on {main}'s stack, and {main} recovers
--DESCRIPTION--
Pins a documented difference (docs/technical.md, "No loop fiber"): revolt/event-loop, and this
extension before the loop ran in place, run such destructors in the loop fiber. This
test is not expected to pass there.
--EXTENSIONS--
kinetis_eventloop
--FILE--
<?php
use Kinetis\EventLoop;
use Kinetis\EventLoop\FiberLocal;

$local = new FiberLocal(fn () => 'initial');
$local->set('main value');

// {main}'s suspension, held throughout: the destructor gets the same object.
$m = EventLoop::getSuspension();

class Yielded
{
    public function __construct(private FiberLocal $local) {}

    public function __destruct()
    {
        echo "destructor: current fiber ", var_export(Fiber::getCurrent(), true), "\n";
        echo "destructor: fiber local ", $this->local->get(), "\n";
        echo "destructor: running ", var_export(EventLoop::getDriver()->isRunning(), true), "\n";

        try {
            EventLoop::run();
        } catch (Error $e) {
            echo "destructor: run(): ", $e->getMessage(), "\n";
        }

        try {
            $s = EventLoop::getSuspension();
            echo "destructor: same {main} suspension ", var_export($s === $GLOBALS['m'], true), "\n";
            $s->suspend();
        } catch (Error $e) {
            echo "destructor: suspend(): ", $e->getMessage(), "\n";
        }
    }
}

// The callback fiber suspends with a value the loop releases on its own stack.
EventLoop::defer(function () use ($local) {
    $local->set('callback value');
    Fiber::suspend(new Yielded($local));
});
EventLoop::defer(function () { echo "next callback runs\n"; });
EventLoop::run();
echo "run() returned\n";

// {main}'s suspension can still suspend and be resumed.
EventLoop::defer(fn () => $m->resume('resumed'));
echo "main: ", $m->suspend(), "\n";

EventLoop::defer(fn () => $m->throw(new LogicException('thrown')));
try {
    $m->suspend();
} catch (LogicException $e) {
    echo "main: ", $e->getMessage(), "\n";
}

// run() still works.
EventLoop::defer(function () { echo "run() works\n"; });
EventLoop::run();
echo "done\n";
?>
--EXPECT--
destructor: current fiber NULL
destructor: fiber local main value
destructor: running true
destructor: run(): The event loop is already running
destructor: same {main} suspension true
destructor: suspend(): The event loop is already running
next callback runs
run() returned
main: resumed
main: thrown
run() works
done
