--TEST--
The error handler of a method callback may release the callback's $this and collect cycles
--DESCRIPTION--
On PHP 8.6, the context reports the $this zend_call_function() pins only while
the callback runs: the error handler runs after the call has returned and may
drop the object or collect cycles while it is still referenced elsewhere.
--EXTENSIONS--
kinetis_eventloop
--FILE--
<?php

use Kinetis\EventLoop;

final class Target
{
    public function __construct(public string $name) {}

    public function tick(string $id): void
    {
        throw new RuntimeException("from {$this->name}");
    }

    public function __destruct()
    {
        echo "destroyed {$this->name}\n";
    }
}

$targets = ['dropped' => new Target('dropped'), 'kept' => new Target('kept')];
$ids = [];

EventLoop::setErrorHandler(function (Throwable $e) use (&$targets, &$ids): void {
    echo "handler: ", $e->getMessage(), "\n";
    if ($e->getMessage() === 'from dropped') {
        EventLoop::cancel($ids['dropped']);
        // The callback's closure now holds the last reference.
        unset($targets['dropped']);
    }
    for ($i = 0; $i < 3; $i++) {
        $cycle = new stdClass;
        $cycle->self = $cycle;
        unset($cycle);
        gc_collect_cycles();
    }
    echo "kept: ", $targets['kept']->name, "\n";
});

$ids['dropped'] = EventLoop::defer($targets['dropped']->tick(...));
$ids['kept'] = EventLoop::defer($targets['kept']->tick(...));
EventLoop::run();
gc_collect_cycles();

echo "after run: ", $targets['kept']->name, "\n";
// The handler holds $targets by reference.
EventLoop::setErrorHandler(null);
unset($targets);
echo "end\n";
?>
--EXPECT--
handler: from dropped
kept: kept
destroyed dropped
handler: from kept
kept: kept
after run: kept
destroyed kept
end
