<?php

declare(strict_types=1);

namespace Revolt\EventLoop\Driver;

/**
 * Runs revolt/event-loop's generic driver test-suite against the native
 * driver of the extension. Copied into revolt/event-loop's test/Driver
 * directory by docker/revolt-suite.sh.
 */
class NativeDriverTest extends DriverTest
{
    public function getFactory(): callable
    {
        return static fn (): NativeDriver => new NativeDriver();
    }

    public function testHandle(): void
    {
        self::assertNull($this->loop->getHandle());
    }

    public function testBackend(): void
    {
        self::assertContains($this->loop->getBackend(), ['epoll', 'kqueue', 'poll', 'select']);
    }
}
