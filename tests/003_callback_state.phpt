--TEST--
Callback state: enable/disable, reference/unreference, getType(), getIdentifiers() and unknown identifiers
--EXTENSIONS--
kinetis_eventloop
--FILE--
<?php

use Kinetis\EventLoop;
use Kinetis\EventLoop\CallbackType;
use Kinetis\EventLoop\InvalidCallbackError;

function state(string $id): string
{
    return sprintf('enabled=%s referenced=%s', json_encode(EventLoop::isEnabled($id)), json_encode(EventLoop::isReferenced($id)));
}

echo "-- types and the identifier list\n";
$ids = [
    'later' => EventLoop::delay(30, function () {}),
    'soon' => EventLoop::defer(function () {}),
    'often' => EventLoop::repeat(30, function () {}),
];
foreach ($ids as $label => $id) {
    echo $label, ': ', EventLoop::getType($id)->name, ', ', state($id), "\n";
}
var_dump(EventLoop::getType($ids['soon']) === CallbackType::Defer);
$listed = EventLoop::getIdentifiers();
sort($listed);
$expected = array_values($ids);
sort($expected);
var_dump($listed === $expected);

EventLoop::cancel($ids['later']);
$listed = EventLoop::getIdentifiers();
printf("after cancelling one: %d listed, cancelled one listed: %s\n", count($listed), json_encode(in_array($ids['later'], $listed, true)));
array_map(EventLoop::cancel(...), $ids);
var_dump(EventLoop::getIdentifiers());

echo "-- disable() then enable() before the loop runs\n";
$beats = 0;
$beat = EventLoop::repeat(0.002, function (string $self) use (&$beats) {
    echo 'beat ', ++$beats, "\n";
    if ($beats === 3) {
        EventLoop::cancel($self);
    }
});
var_dump(EventLoop::disable($beat) === $beat);
echo state($beat), "\n";
var_dump(EventLoop::enable($beat) === $beat);
echo state($beat), "\n";
EventLoop::run();

echo "-- an unreferenced callback does not keep run() going\n";
$idle = EventLoop::repeat(0.001, function () { echo "unreferenced repeat ran\n"; });
var_dump(EventLoop::unreference($idle) === $idle);
echo state($idle), "\n";
EventLoop::run();
echo "run() returned\n";
var_dump(EventLoop::reference($idle) === $idle);
echo state($idle), "\n";
EventLoop::cancel($idle);

echo "-- unknown identifiers\n";
foreach (['enable', 'reference', 'getType', 'isEnabled', 'isReferenced'] as $method) {
    try {
        EventLoop::$method('no-such-callback');
        echo "$method: no exception\n";
    } catch (InvalidCallbackError $e) {
        echo "$method throws: ", $e->getMessage(), "\n";
    }
}
foreach (['disable', 'unreference'] as $method) {
    echo "$method returns: ", var_export(EventLoop::$method('no-such-callback'), true), "\n";
}
var_dump(EventLoop::cancel('no-such-callback'));

?>
--EXPECT--
-- types and the identifier list
later: Delay, enabled=true referenced=true
soon: Defer, enabled=true referenced=true
often: Repeat, enabled=true referenced=true
bool(true)
bool(true)
after cancelling one: 2 listed, cancelled one listed: false
array(0) {
}
-- disable() then enable() before the loop runs
bool(true)
enabled=false referenced=true
bool(true)
enabled=true referenced=true
beat 1
beat 2
beat 3
-- an unreferenced callback does not keep run() going
bool(true)
enabled=true referenced=false
run() returned
bool(true)
enabled=true referenced=true
-- unknown identifiers
enable throws: Invalid callback identifier no-such-callback
reference throws: Invalid callback identifier no-such-callback
getType throws: Invalid callback identifier no-such-callback
isEnabled throws: Invalid callback identifier no-such-callback
isReferenced throws: Invalid callback identifier no-such-callback
disable returns: 'no-such-callback'
unreference returns: 'no-such-callback'
NULL
