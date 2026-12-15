--TEST--
setErrorHandler(): receives what callbacks and microtasks throw, the loop carries on, it may cancel the failing callback, and null removes it
--EXTENSIONS--
kinetis_eventloop
--FILE--
<?php

use Kinetis\EventLoop;

var_dump(EventLoop::getErrorHandler());

$handled = [];
$handler = function (\Throwable $thrown) use (&$handled) {
    $handled[] = $thrown::class . '(' . $thrown->getMessage() . ')';
};
EventLoop::setErrorHandler($handler);
var_dump(EventLoop::getErrorHandler() === $handler);

echo "-- deferred callbacks and microtasks\n";
EventLoop::defer(function () {
    throw new LogicException('deferred failed');
});
EventLoop::defer(function () {
    echo "the next deferred callback still runs\n";
});
EventLoop::queue(function () {
    throw new DomainException('microtask failed');
});
EventLoop::queue(function () {
    echo "the next microtask still runs\n";
});
EventLoop::run();
echo "run() returned normally\n";
echo implode("\n", $handled), "\n";

echo "-- the handler cancels a repeat that keeps failing\n";
$failing = null;
EventLoop::setErrorHandler(function (\Throwable $thrown) use (&$failing) {
    echo 'handler got: ', $thrown->getMessage(), "\n";
    EventLoop::cancel($failing);
    EventLoop::getDriver()->stop();
});
$failing = EventLoop::repeat(0, function () {
    throw new UnexpectedValueException('repeat failed');
});
EventLoop::run();
var_dump(in_array($failing, EventLoop::getIdentifiers(), true));

EventLoop::setErrorHandler(null);
var_dump(EventLoop::getErrorHandler());

?>
--EXPECT--
NULL
bool(true)
-- deferred callbacks and microtasks
the next microtask still runs
the next deferred callback still runs
run() returned normally
DomainException(microtask failed)
LogicException(deferred failed)
-- the handler cancels a repeat that keeps failing
handler got: repeat failed
bool(false)
NULL
