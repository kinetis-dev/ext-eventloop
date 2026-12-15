--TEST--
EventLoop::setDriver() with a userland Driver delegates every facade call to it
--EXTENSIONS--
kinetis_eventloop
pcntl
--FILE--
<?php

use Kinetis\EventLoop;
use Kinetis\EventLoop\CallbackType;
use Kinetis\EventLoop\Driver;
use Kinetis\EventLoop\Driver\NativeDriver;
use Kinetis\EventLoop\Suspension;

final class LoggingDriver implements Driver
{
    public array $calls = [];

    public function __construct(private readonly Driver $inner) {}

    private function log(string $method, array $args): void
    {
        $this->calls[] = $method;
    }

    public function run(): void { $this->log(__FUNCTION__, func_get_args()); $this->inner->run(); }
    public function stop(): void { $this->log(__FUNCTION__, func_get_args()); $this->inner->stop(); }
    public function getSuspension(): Suspension { $this->log(__FUNCTION__, func_get_args()); return $this->inner->getSuspension(); }
    public function isRunning(): bool { $this->log(__FUNCTION__, func_get_args()); return $this->inner->isRunning(); }
    public function queue(Closure $closure, mixed ...$args): void { $this->log(__FUNCTION__, func_get_args()); $this->inner->queue($closure, ...$args); }
    public function defer(Closure $closure): string { $this->log(__FUNCTION__, func_get_args()); return $this->inner->defer($closure); }
    public function delay(float $delay, Closure $closure): string { $this->log(__FUNCTION__, func_get_args()); return $this->inner->delay($delay, $closure); }
    public function repeat(float $interval, Closure $closure): string { $this->log(__FUNCTION__, func_get_args()); return $this->inner->repeat($interval, $closure); }
    public function onReadable(mixed $stream, Closure $closure): string { $this->log(__FUNCTION__, func_get_args()); return $this->inner->onReadable($stream, $closure); }
    public function onWritable(mixed $stream, Closure $closure): string { $this->log(__FUNCTION__, func_get_args()); return $this->inner->onWritable($stream, $closure); }
    public function onSignal(int $signal, Closure $closure): string { $this->log(__FUNCTION__, func_get_args()); return $this->inner->onSignal($signal, $closure); }
    public function enable(string $callbackId): string { $this->log(__FUNCTION__, func_get_args()); return $this->inner->enable($callbackId); }
    public function cancel(string $callbackId): void { $this->log(__FUNCTION__, func_get_args()); $this->inner->cancel($callbackId); }
    public function disable(string $callbackId): string { $this->log(__FUNCTION__, func_get_args()); return $this->inner->disable($callbackId); }
    public function reference(string $callbackId): string { $this->log(__FUNCTION__, func_get_args()); return $this->inner->reference($callbackId); }
    public function unreference(string $callbackId): string { $this->log(__FUNCTION__, func_get_args()); return $this->inner->unreference($callbackId); }
    public function setErrorHandler(?Closure $errorHandler): void { $this->log(__FUNCTION__, func_get_args()); $this->inner->setErrorHandler($errorHandler); }
    public function getErrorHandler(): ?Closure { $this->log(__FUNCTION__, func_get_args()); return $this->inner->getErrorHandler(); }
    public function getHandle(): mixed { return $this->inner->getHandle(); }
    public function getIdentifiers(): array { $this->log(__FUNCTION__, func_get_args()); return $this->inner->getIdentifiers(); }
    public function getType(string $callbackId): CallbackType { $this->log(__FUNCTION__, func_get_args()); return $this->inner->getType($callbackId); }
    public function isEnabled(string $callbackId): bool { $this->log(__FUNCTION__, func_get_args()); return $this->inner->isEnabled($callbackId); }
    public function isReferenced(string $callbackId): bool { $this->log(__FUNCTION__, func_get_args()); return $this->inner->isReferenced($callbackId); }
    public function __debugInfo(): array { return $this->inner->__debugInfo(); }
}

$driver = new LoggingDriver(new NativeDriver());
EventLoop::setDriver($driver);
var_dump(EventLoop::getDriver() === $driver);

EventLoop::setErrorHandler(fn (Throwable $e) => print("handled: {$e->getMessage()}\n"));
var_dump(EventLoop::getErrorHandler() instanceof Closure);
EventLoop::queue(fn (int $x) => print("microtask $x\n"), 1);
$defer = EventLoop::defer(function () {});
$delay = EventLoop::delay(0.001, function () {});
$repeat = EventLoop::repeat(0.001, function (string $id) { EventLoop::cancel($id); });
$readable = EventLoop::onReadable(STDIN, function () {});
$writable = EventLoop::onWritable(STDOUT, function (string $id) { EventLoop::cancel($id); });
$signal = EventLoop::onSignal(SIGUSR2, function () {});
EventLoop::disable($readable);
EventLoop::enable($readable);
EventLoop::unreference($readable);
EventLoop::reference($readable);
var_dump(EventLoop::getType($signal) === CallbackType::Signal);
var_dump(EventLoop::isEnabled($signal), EventLoop::isReferenced($signal));
var_dump(count(EventLoop::getIdentifiers()));
EventLoop::cancel($readable);
EventLoop::cancel($signal);
EventLoop::defer(fn () => throw new Exception("boom"));
EventLoop::run();

$suspension = EventLoop::getSuspension();
EventLoop::defer(fn () => $suspension->resume("ok"));
var_dump($suspension->suspend());

echo implode(",", $driver->calls), "\n";

// The driver cannot be swapped while it is running.
EventLoop::defer(function () {
    try {
        EventLoop::setDriver(new NativeDriver());
    } catch (Error $e) {
        echo $e->getMessage(), "\n";
    }
});
EventLoop::run();

EventLoop::setDriver(new NativeDriver());
var_dump(get_class(EventLoop::getDriver()));

?>
--EXPECT--
bool(true)
bool(true)
bool(true)
bool(true)
bool(true)
int(6)
microtask 1
handled: boom
string(2) "ok"
setErrorHandler,getErrorHandler,queue,defer,delay,repeat,onReadable,onWritable,onSignal,disable,enable,unreference,reference,getType,isEnabled,isReferenced,getIdentifiers,cancel,cancel,defer,run,cancel,cancel,getSuspension,defer
Can't swap the event loop driver while the driver is running
string(37) "Kinetis\EventLoop\Driver\NativeDriver"
