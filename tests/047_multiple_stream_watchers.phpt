--TEST--
Several readable and writable callbacks on the same stream, and regular files, on every native backend
--EXTENSIONS--
kinetis_eventloop
--FILE--
<?php

use Kinetis\EventLoop;
use Kinetis\EventLoop\Driver\NativeDriver;

$backends = ['select'];
if (PHP_OS_FAMILY === 'Linux') {
    $backends = ['epoll', 'poll', 'select'];
} elseif (PHP_OS_FAMILY !== 'Windows') {
    $backends = ['kqueue', 'poll', 'select'];
}

foreach ($backends as $backend) {
    putenv("KINETIS_EVENTLOOP_NATIVE_BACKEND=$backend");
    $driver = new NativeDriver();
    echo $driver->getBackend(), ": ";

    [$a, $b] = stream_socket_pair(STREAM_PF_UNIX, STREAM_SOCK_STREAM, STREAM_IPPROTO_IP);
    fwrite($b, "data");

    $log = [];
    foreach (['r1', 'r2'] as $name) {
        $driver->onReadable($a, function (string $id, $stream) use ($driver, $name, &$log) {
            $log[] = $name;
            $driver->cancel($id);
        });
    }
    foreach (['w1', 'w2'] as $name) {
        $driver->onWritable($a, function (string $id) use ($driver, $name, &$log) {
            $log[] = $name;
            $driver->cancel($id);
        });
    }

    $file = tmpfile();
    $driver->onReadable($file, function (string $id) use ($driver, &$log) {
        $log[] = "file";
        $driver->cancel($id);
    });

    $driver->run();
    sort($log);
    echo implode(",", $log), "\n";
    fclose($a);
    fclose($b);
    fclose($file);
}

putenv("KINETIS_EVENTLOOP_NATIVE_BACKEND");

?>
--EXPECTF--
%s: file,r1,r2,w1,w2
%s: file,r1,r2,w1,w2
%A
