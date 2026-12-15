--TEST--
A forked child has its own signal pipe: a signal raised in one process cannot wake, or be drained by, the other
--EXTENSIONS--
kinetis_eventloop
pcntl
posix
--SKIPIF--
<?php
if (!function_exists('pcntl_fork')) die('skip pcntl_fork() required');
if (!is_dir('/dev/fd')) die('skip /dev/fd required');
?>
--FILE--
<?php

use Kinetis\EventLoop;

// Inodes of the FIFOs (pipes) the process has open above stdio: the
// extension's signal pipe, and any pipe the process inherited (a CI runner can
// leak one), which is filtered out with the set taken before the loop runs.
function fifo_inodes(): array {
    $inodes = [];
    foreach (scandir('/dev/fd') as $fd) {
        if (!ctype_digit($fd) || (int) $fd <= 2) {
            continue;
        }
        // php://fd duplicates the descriptor: fstat() works where stat() on
        // /dev/fd/N does not (ZTS resolves the path through its virtual CWD).
        $stream = @fopen("php://fd/$fd", 'r');
        if ($stream === false) {
            continue;
        }
        $st = fstat($stream);
        fclose($stream);
        if ($st !== false && ($st['mode'] & 0170000) === 0010000) {
            $inodes[] = $st['ino'];
        }
    }
    sort($inodes);
    return array_values(array_unique($inodes));
}

$inherited = fifo_inodes();

// Watchers are activated in the next tick: run one, so that the signal pipe exists.
$usr2 = EventLoop::onSignal(SIGUSR2, function (): void {});
EventLoop::unreference($usr2);
EventLoop::delay(0, function (): void {});
EventLoop::run();
$parent = getmypid();
$parentPipes = fifo_inodes();
$parentSignalPipe = array_diff($parentPipes, $inherited);
echo "parent has a signal pipe: ", var_export($parentSignalPipe !== [], true), "\n";

function wait_for_usr1(): void {
    EventLoop::onSignal(SIGUSR1, function (string $id): void {
        echo "SIGUSR1 in ", getmypid() === $GLOBALS['parent'] ? 'parent' : 'child', "\n";
        EventLoop::cancel($id);
    });
    EventLoop::delay(0.01, function (): void {
        posix_kill(getmypid(), SIGUSR1);
    });
    EventLoop::run();
}

$pid = pcntl_fork();
if ($pid === 0) {
    $childPipes = fifo_inodes();
    echo "child has a signal pipe: ", var_export(array_diff($childPipes, $inherited) !== [], true), "\n";
    echo "child shares the parent's pipe: ", var_export(array_intersect($parentSignalPipe, $childPipes) !== [], true), "\n";

    // Signals work in the child, with its own pipe.
    wait_for_usr1();
    exit(0);
}

pcntl_waitpid($pid, $status);
echo "child exit status: ", pcntl_wexitstatus($status), "\n";
echo "parent pipe unchanged: ", var_export(fifo_inodes() === $parentPipes, true), "\n";

wait_for_usr1();
echo "done\n";
?>
--EXPECT--
parent has a signal pipe: true
child has a signal pipe: true
child shares the parent's pipe: false
SIGUSR1 in child
child exit status: 0
parent pipe unchanged: true
SIGUSR1 in parent
done
