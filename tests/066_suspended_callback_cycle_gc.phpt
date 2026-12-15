--TEST--
A callback suspended forever is collected with its cycle, whatever $this it is bound to
--DESCRIPTION--
PHP 8.6's zend_call_function() holds a reference to the called function's
$this for the duration of the call, which the cycle collector cannot see: the
callback fiber's context and the object a callback is bound to must still be
collectable while the callback is suspended.
--EXTENSIONS--
kinetis_eventloop
--FILE--
<?php

use Kinetis\EventLoop;
use Kinetis\EventLoop\Suspension;

final class Holder
{
    public ?Suspension $suspension = null;

    public function __construct(private string $name) {}

    public function suspend(): void
    {
        $this->suspension = EventLoop::getSuspension();
        $this->suspension->suspend();
    }

    public function closure(): Closure
    {
        return function (): void {
            $this->suspend();
        };
    }

    public function __destruct()
    {
        echo "destroyed {$this->name}\n";
    }
}

// Static closure: only the callback fiber's context is bound.
$holder = new Holder('static closure');
EventLoop::queue(static fn () => $holder->suspend());
unset($holder);
EventLoop::run();
gc_collect_cycles();
echo "after run\n";

// Closure bound to the object that is part of the cycle.
$holder = new Holder('bound closure');
EventLoop::defer($holder->closure());
unset($holder);
EventLoop::run();
gc_collect_cycles();
echo "after run\n";

// First-class callable of a method.
$holder = new Holder('method');
EventLoop::delay(0, $holder->suspend(...));
unset($holder);
EventLoop::run();
gc_collect_cycles();
echo "after run\n";

echo "end\n";
?>
--EXPECT--
destroyed static closure
after run
destroyed bound closure
after run
destroyed method
after run
end
