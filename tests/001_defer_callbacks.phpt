--TEST--
defer(): callbacks run once each, first in first out, get their own identifier, and may defer or cancel
--EXTENSIONS--
kinetis_eventloop
--FILE--
<?php

use Kinetis\EventLoop;
use Kinetis\EventLoop\InvalidCallbackError;

$trace = [];
$seen = [];

foreach (['alpha', 'beta', 'gamma'] as $name) {
    $seen[$name] = EventLoop::defer(function (string $self) use ($name, &$trace, &$seen) {
        $trace[] = $name . ($self === $seen[$name] ? '(own id)' : '(foreign id)');

        if ($name === 'beta') {
            // Deferred from inside a deferred callback: still runs in this run().
            EventLoop::defer(function () use (&$trace) {
                $trace[] = 'beta-child';
            });
        }
    });
}

$dropped = EventLoop::defer(function () use (&$trace) {
    $trace[] = 'dropped';
});
EventLoop::cancel($dropped);

$selfCancel = EventLoop::defer(function (string $self) use (&$trace) {
    EventLoop::cancel($self);
    $trace[] = 'self-cancelled';
});

EventLoop::run();
echo implode(' ', $trace), "\n";

// Nothing is left behind: a second run() has nothing to do.
$trace = [];
EventLoop::run();
var_dump($trace, EventLoop::getIdentifiers());

foreach (['dropped' => $dropped, 'self-cancelled' => $selfCancel, 'alpha' => $seen['alpha']] as $label => $id) {
    try {
        EventLoop::isEnabled($id);
        echo "$label: still known\n";
    } catch (InvalidCallbackError $e) {
        echo "$label: ", $e->getMessage() === "Invalid callback identifier $id" ? 'gone' : $e->getMessage(), "\n";
    }
}

?>
--EXPECT--
alpha(own id) beta(own id) gamma(own id) self-cancelled beta-child
array(0) {
}
array(0) {
}
dropped: gone
self-cancelled: gone
alpha: gone
