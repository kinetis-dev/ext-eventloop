<?php

/**
 * Asserts that every public class of revolt/event-loop 1.x resolves, through
 * the autoloader of the suite being run (which loads docker/revolt-aliases.php),
 * to the internal class of the same name under Kinetis\ that the
 * kinetis_eventloop extension provides, and never to userland code.
 *
 *   php -r 'require "vendor/autoload.php"; require "/src/tests/revolt/assert-internal.php";'
 */

$classes = [
    'Revolt\EventLoop',
    'Revolt\EventLoop\CallbackType',
    'Revolt\EventLoop\Driver',
    'Revolt\EventLoop\DriverFactory',
    'Revolt\EventLoop\FiberLocal',
    'Revolt\EventLoop\InvalidCallbackError',
    'Revolt\EventLoop\Suspension',
    'Revolt\EventLoop\UncaughtThrowable',
    'Revolt\EventLoop\UnsupportedFeatureException',
    'Revolt\EventLoop\Driver\EvDriver',
    'Revolt\EventLoop\Driver\EventDriver',
    'Revolt\EventLoop\Driver\IoPollDriver',
    'Revolt\EventLoop\Driver\StreamSelectDriver',
    'Revolt\EventLoop\Driver\TracingDriver',
    'Revolt\EventLoop\Driver\UvDriver',
    'Revolt\EventLoop\Internal\AbstractDriver',
    'Revolt\EventLoop\Internal\DriverSuspension',
];

$failures = 0;

foreach ($classes as $class) {
    $expected = 'Kinetis\\' . substr($class, strlen('Revolt\\'));
    $exists = class_exists($class) || interface_exists($class);
    $reflection = $exists ? new ReflectionClass($class) : null;
    $ok = $reflection && $reflection->isInternal() && $reflection->getName() === $expected;
    printf("%-50s %s\n", $class, $ok ? "-> $expected (internal)" : ($exists ? 'USERLAND or wrong target: ' . $reflection->getName() : 'MISSING'));
    $failures += $ok ? 0 : 1;
}

$driver = Revolt\EventLoop::getDriver();
printf("%-50s %s\n", 'EventLoop::getDriver()', get_class($driver));
$failures += $driver instanceof Revolt\EventLoop\Driver && (new ReflectionObject($driver))->isInternal() ? 0 : 1;

if ($failures) {
    fwrite(STDERR, "$failures class(es) are not provided by the extension\n");
    exit(1);
}

echo "All revolt/event-loop classes resolve to the extension's Kinetis\\ classes.\n";
