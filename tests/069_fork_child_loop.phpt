--TEST--
A forked child keeps using the event loop it inherited, and freeing it leaves the child's descriptors open
--DESCRIPTION--
A kqueue is not inherited by fork(): the child must not use (or close) the
parent's kqueue descriptor number, which the child may have reused. An epoll
instance is inherited: the child must not change the parent's registrations.
Either way the child registers its streams and the signal pipe again.
--EXTENSIONS--
kinetis_eventloop
pcntl
posix
--SKIPIF--
<?php
if (!function_exists('pcntl_fork')) die('skip pcntl_fork() required');
?>
--FILE--
<?php

use Kinetis\EventLoop;

[$a, $b] = stream_socket_pair(STREAM_PF_UNIX, STREAM_SOCK_STREAM, STREAM_IPPROTO_IP);

// Registered before the fork: a stream watcher and a signal watcher (signal pipe).
$parentSignal = EventLoop::onSignal(SIGUSR2, function (): void {
    echo "SIGUSR2 in ", getmypid() === $GLOBALS['parent'] ? 'parent' : 'child', "\n";
});
EventLoop::unreference($parentSignal);
$parent = getmypid();

EventLoop::onReadable($a, function (string $id, $stream): void {
    echo "parent read: ", fread($stream, 16), "\n";
    EventLoop::cancel($id);
});
fwrite($b, "before");
EventLoop::run();

// A driver the child frees without using it.
$unused = (new EventLoop\DriverFactory())->create();

$pid = pcntl_fork();
if ($pid === -1) {
    die("fork failed\n");
}

if ($pid === 0) {
    // Opened first, so that they take the lowest free numbers: those of the
    // parent's kqueue descriptors, which the child does not inherit.
    $held = [];
    for ($i = 0; $i < 8; $i++) {
        $held[] = fopen('/dev/null', 'r');
    }

    [$c, $d] = stream_socket_pair(STREAM_PF_UNIX, STREAM_SOCK_STREAM, STREAM_IPPROTO_IP);
    EventLoop::onReadable($c, function (string $id, $stream): void {
        echo "child read: ", fread($stream, 16), "\n";
        EventLoop::cancel($id);
    });
    fwrite($d, "child");

    EventLoop::onSignal(SIGUSR1, function (string $id): void {
        echo "SIGUSR1 in child\n";
        EventLoop::cancel($id);
    });
    EventLoop::delay(0.01, function (): void {
        posix_kill(getmypid(), SIGUSR2);
        posix_kill(getmypid(), SIGUSR1);
    });
    EventLoop::run();

    // Freeing the inherited drivers must not close the child's descriptors.
    unset($unused);
    EventLoop::setDriver((new EventLoop\DriverFactory())->create());
    gc_collect_cycles();
    $open = 0;
    foreach ($held as $stream) {
        $open += fstat($stream) !== false ? 1 : 0;
    }
    echo "child streams still open: $open/8\n";
    exit(0);
}

pcntl_waitpid($pid, $status);
echo "child exit status: ", pcntl_wexitstatus($status), "\n";

// The parent's loop is unaffected.
EventLoop::onReadable($a, function (string $id, $stream): void {
    echo "parent read: ", fread($stream, 16), "\n";
    EventLoop::cancel($id);
});
fwrite($b, "after");
EventLoop::onSignal(SIGUSR1, function (string $id): void {
    echo "SIGUSR1 in parent\n";
    EventLoop::cancel($id);
});
EventLoop::delay(0.01, function (): void {
    posix_kill(getmypid(), SIGUSR2);
    posix_kill(getmypid(), SIGUSR1);
});
EventLoop::run();
echo "done\n";
?>
--EXPECT--
parent read: before
child read: child
SIGUSR2 in child
SIGUSR1 in child
child streams still open: 8/8
child exit status: 0
parent read: after
SIGUSR2 in parent
SIGUSR1 in parent
done
