--TEST--
Reflection shows no extension-only private helper methods on Revolt's classes, except DriverSuspension's
--DESCRIPTION--
The extension's fiber bodies and helper callables are methods of the
extension-only Internal\CallbackFiber class. DriverSuspension keeps
resumeFiber() and throwIntoFiber(), which name the callback in
UncaughtThrowable messages (docs/technical.md, "Differences from revolt/event-loop").
getHandle() is declared by each driver, as in revolt/event-loop.
--EXTENSIONS--
kinetis_eventloop
--FILE--
<?php

$classes = [
    Kinetis\EventLoop::class,
    Kinetis\EventLoop\FiberLocal::class,
    Kinetis\EventLoop\DriverFactory::class,
    Kinetis\EventLoop\InvalidCallbackError::class,
    Kinetis\EventLoop\UncaughtThrowable::class,
    Kinetis\EventLoop\Internal\AbstractDriver::class,
    Kinetis\EventLoop\Internal\DriverSuspension::class,
    Kinetis\EventLoop\Driver\NativeDriver::class,
    Kinetis\EventLoop\Driver\StreamSelectDriver::class,
    Kinetis\EventLoop\Driver\TracingDriver::class,
];

foreach ($classes as $class) {
    $private = [];
    foreach ((new ReflectionClass($class))->getMethods(ReflectionMethod::IS_PRIVATE) as $method) {
        if ($method->getDeclaringClass()->getName() === $class && !$method->isConstructor()) {
            $private[] = $method->getName();
        }
    }
    sort($private);
    echo $class, ": ", $private ? implode(', ', $private) : '-', "\n";
}

foreach ([Kinetis\EventLoop\Internal\AbstractDriver::class, Kinetis\EventLoop\Driver\NativeDriver::class,
    Kinetis\EventLoop\Driver\StreamSelectDriver::class, Kinetis\EventLoop\Driver\EvDriver::class] as $class) {
    echo $class, "::getHandle() declared by ", (new ReflectionMethod($class, 'getHandle'))->getDeclaringClass()->getName(), "\n";
}
?>
--EXPECT--
Kinetis\EventLoop: -
Kinetis\EventLoop\FiberLocal: -
Kinetis\EventLoop\DriverFactory: -
Kinetis\EventLoop\InvalidCallbackError: -
Kinetis\EventLoop\UncaughtThrowable: -
Kinetis\EventLoop\Internal\AbstractDriver: -
Kinetis\EventLoop\Internal\DriverSuspension: resumeFiber, throwIntoFiber
Kinetis\EventLoop\Driver\NativeDriver: -
Kinetis\EventLoop\Driver\StreamSelectDriver: handleSignal
Kinetis\EventLoop\Driver\TracingDriver: -
Kinetis\EventLoop\Internal\AbstractDriver::getHandle() declared by Kinetis\EventLoop\Driver
Kinetis\EventLoop\Driver\NativeDriver::getHandle() declared by Kinetis\EventLoop\Driver\NativeDriver
Kinetis\EventLoop\Driver\StreamSelectDriver::getHandle() declared by Kinetis\EventLoop\Driver\StreamSelectDriver
Kinetis\EventLoop\Driver\EvDriver::getHandle() declared by Kinetis\EventLoop\Driver\EvDriver
