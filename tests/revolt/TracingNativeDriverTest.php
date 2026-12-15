<?php

declare(strict_types=1);

namespace Revolt\EventLoop\Driver;

/**
 * revolt/event-loop's TracingDriverTest wraps StreamSelectDriver; this one
 * wraps the native driver of the extension.
 */
class TracingNativeDriverTest extends DriverTest
{
    public function getFactory(): callable
    {
        return static fn (): TracingDriver => new TracingDriver(new NativeDriver());
    }

    /**
     * @dataProvider provideRegistrationArgs
     * @group memoryleak
     */
    public function testNoMemoryLeak(string $type, array $args): void
    {
        // Skip, because the driver intentionally leaks
        self::assertTrue(true);
    }
}
