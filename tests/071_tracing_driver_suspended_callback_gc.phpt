--TEST--
A callback suspended forever under TracingDriver is collected with its cycle
--DESCRIPTION--
TracingDriver invokes the wrapped callback from invokeWrapped(): the closure it
holds during the call and, on PHP 8.6, the $this zend_call_function() pins must
stay visible to the cycle collector while the callback is suspended.
--EXTENSIONS--
kinetis_eventloop
--FILE--
<?php

use Kinetis\EventLoop;
use Kinetis\EventLoop\Driver\TracingDriver;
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

    public function __destruct()
    {
        echo "destroyed {$this->name}\n";
    }
}

EventLoop::setDriver(new TracingDriver(new EventLoop\Driver\NativeDriver()));

$holder = new Holder('static closure');
EventLoop::defer(static fn () => $holder->suspend());
unset($holder);
EventLoop::run();
gc_collect_cycles();
echo "after run\n";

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
destroyed method
after run
end
