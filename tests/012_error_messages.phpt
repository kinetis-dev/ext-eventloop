--TEST--
Exact error messages: wrong argument types and counts, unknown identifiers, negative delays and intervals, non-stream values
--EXTENSIONS--
kinetis_eventloop
--FILE--
<?php

/*
 * Identical to revolt/event-loop 1.1.0: the InvalidCallbackError and
 * delay/interval messages, and the TypeError texts up to the point where
 * userland PHP appends ", called in <file> on line <n>" (internal functions
 * never do).
 * The extension's own, as for every internal function: ArgumentCountError
 * reads "expects at least N argument(s), M given" where userland reads
 * "Too few arguments to function ..., M passed in ... and exactly N expected".
 * A value that is not a stream is accepted by onReadable()/onWritable() (the
 * parameter is mixed, as in Revolt) and refused once the loop activates the
 * callback: userland only assert()s is_resource() there.
 */

use Kinetis\EventLoop;

function attempt(string $what, callable $call): void
{
    try {
        $call();
        echo "$what: no error\n";
    } catch (\Throwable $e) {
        echo "$what\n    ", $e::class, ': ', $e->getMessage(), "\n";
    }
}

$noop = function () {};
$driver = EventLoop::getDriver();

echo "== callback of the wrong type\n";
attempt('defer(string)', fn () => EventLoop::defer('strtoupper'));
attempt('delay(float, int)', fn () => EventLoop::delay(0.5, 17));
attempt('onWritable(resource, array)', fn () => EventLoop::onWritable(STDOUT, ['not', 'callable']));
attempt('queue(null)', fn () => EventLoop::queue(null));
attempt('setErrorHandler(string)', fn () => EventLoop::setErrorHandler('var_dump'));
attempt('Driver::repeat(float, stdClass)', fn () => $driver->repeat(1.0, new stdClass()));

echo "== other parameters of the wrong type\n";
attempt('delay(string, Closure)', fn () => EventLoop::delay('later', $noop));
attempt('onSignal(string, Closure)', fn () => EventLoop::onSignal('SIGINT', $noop));
attempt('enable(array)', fn () => EventLoop::enable([]));
attempt('Suspension::throw(string)', fn () => EventLoop::getSuspension()->throw('oops'));

echo "== too few arguments\n";
attempt('defer()', fn () => EventLoop::defer());
attempt('onReadable(resource)', fn () => EventLoop::onReadable(STDIN));
attempt('Driver::delay(float)', fn () => $driver->delay(1.0));

echo "== unknown callback identifiers\n";
attempt('enable()', fn () => EventLoop::enable('ghost-1'));
attempt('getType()', fn () => EventLoop::getType('ghost-2'));
attempt('Driver::reference()', fn () => $driver->reference('ghost-3'));

echo "== negative delay or interval\n";
attempt('delay(-1)', fn () => EventLoop::delay(-1, $noop));
attempt('repeat(-0.001)', fn () => EventLoop::repeat(-0.001, $noop));
attempt('Driver::delay(-5)', fn () => $driver->delay(-5, $noop));
attempt('Driver::repeat(-INF)', fn () => $driver->repeat(-INF, $noop));

echo "== not a stream (refused by run())\n";
$closed = fopen('php://memory', 'r');
fclose($closed);
foreach (['onReadable' => 4096, 'onWritable' => 'php://stdout'] as $method => $notStream) {
    $id = EventLoop::$method($notStream, $noop);
    attempt("$method(" . get_debug_type($notStream) . ') then run()', fn () => EventLoop::run());
    EventLoop::cancel($id);
}
$id = EventLoop::onReadable($closed, $noop);
attempt('onReadable(closed resource) then run()', fn () => EventLoop::run());
EventLoop::cancel($id);

var_dump(EventLoop::getIdentifiers());

?>
--EXPECT--
== callback of the wrong type
defer(string)
    TypeError: Kinetis\EventLoop::defer(): Argument #1 ($closure) must be of type Closure, string given
delay(float, int)
    TypeError: Kinetis\EventLoop::delay(): Argument #2 ($closure) must be of type Closure, int given
onWritable(resource, array)
    TypeError: Kinetis\EventLoop::onWritable(): Argument #2 ($closure) must be of type Closure, array given
queue(null)
    TypeError: Kinetis\EventLoop::queue(): Argument #1 ($closure) must be of type Closure, null given
setErrorHandler(string)
    TypeError: Kinetis\EventLoop::setErrorHandler(): Argument #1 ($errorHandler) must be of type ?Closure, string given
Driver::repeat(float, stdClass)
    TypeError: Kinetis\EventLoop\Internal\AbstractDriver::repeat(): Argument #2 ($closure) must be of type Closure, stdClass given
== other parameters of the wrong type
delay(string, Closure)
    TypeError: Kinetis\EventLoop::delay(): Argument #1 ($delay) must be of type float, string given
onSignal(string, Closure)
    TypeError: Kinetis\EventLoop::onSignal(): Argument #1 ($signal) must be of type int, string given
enable(array)
    TypeError: Kinetis\EventLoop::enable(): Argument #1 ($callbackId) must be of type string, array given
Suspension::throw(string)
    TypeError: Kinetis\EventLoop\Internal\DriverSuspension::throw(): Argument #1 ($throwable) must be of type Throwable, string given
== too few arguments
defer()
    ArgumentCountError: Kinetis\EventLoop::defer() expects at least 1 argument, 0 given
onReadable(resource)
    ArgumentCountError: Kinetis\EventLoop::onReadable() expects at least 2 arguments, 1 given
Driver::delay(float)
    ArgumentCountError: Kinetis\EventLoop\Internal\AbstractDriver::delay() expects at least 2 arguments, 1 given
== unknown callback identifiers
enable()
    Kinetis\EventLoop\InvalidCallbackError: Invalid callback identifier ghost-1
getType()
    Kinetis\EventLoop\InvalidCallbackError: Invalid callback identifier ghost-2
Driver::reference()
    Kinetis\EventLoop\InvalidCallbackError: Invalid callback identifier ghost-3
== negative delay or interval
delay(-1)
    Error: Delay must be greater than or equal to zero
repeat(-0.001)
    Error: Interval must be greater than or equal to zero
Driver::delay(-5)
    Error: Delay must be greater than or equal to zero
Driver::repeat(-INF)
    Error: Interval must be greater than or equal to zero
== not a stream (refused by run())
onReadable(int) then run()
    Error: Invalid stream: expected a stream resource, int given
onWritable(string) then run()
    Error: Invalid stream: expected a stream resource, string given
onReadable(closed resource) then run()
    Error: Invalid stream resource: ensure all callbacks on closed stream resources are cancelled
array(0) {
}
