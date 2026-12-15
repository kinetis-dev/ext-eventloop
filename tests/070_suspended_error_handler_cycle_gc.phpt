--TEST--
An error handler suspended forever is collected with its cycle, and does not keep the driver alive
--DESCRIPTION--
The error handler runs in its own fiber (Internal\AbstractDriver::errorCallback(),
bound to the driver). PHP 8.6's zend_call_function() holds references to the
$this of the functions it calls (the driver, a bound handler's object) that the
cycle collector cannot see while the handler is suspended.
--EXTENSIONS--
kinetis_eventloop
--FILE--
<?php

use Kinetis\EventLoop;
use Kinetis\EventLoop\Suspension;

final class Handler
{
    public ?Suspension $suspension = null;

    public function __construct(private string $name) {}

    public function handle(Throwable $e): void
    {
        echo "handling: ", $e->getMessage(), "\n";
        $this->suspension = EventLoop::getSuspension();
        $this->suspension->suspend();
    }

    public function __destruct()
    {
        echo "destroyed {$this->name}\n";
    }
}

$driver = (new EventLoop\DriverFactory())->create();
EventLoop::setDriver($driver);
$driverRef = WeakReference::create($driver);
unset($driver);

$handler = new Handler('bound handler');
EventLoop::setErrorHandler($handler->handle(...));
unset($handler);
EventLoop::defer(static function (): void {
    throw new RuntimeException('thrown');
});
EventLoop::run();
EventLoop::setErrorHandler(null);
gc_collect_cycles();
echo "after run\n";

// Replace the driver: the old one, whose error handler fiber is suspended
// forever, must be collectable.
EventLoop::setDriver((new EventLoop\DriverFactory())->create());
gc_collect_cycles();
echo "old driver collected: ", var_export($driverRef->get() === null, true), "\n";
echo "end\n";
?>
--EXPECT--
handling: thrown
destroyed bound handler
after run
old driver collected: true
end
