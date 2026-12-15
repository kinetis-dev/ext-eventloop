<?php

/**
 * Stub for the kinetis_eventloop extension: the API of revolt/event-loop 1.x
 * (v1.1.0) under the Kinetis\ namespace.
 *
 * Regenerate kinetis_eventloop_arginfo.h with php-src's build/gen_stub.php
 * (see docker/gen-stub.sh); never edit the generated header by hand.
 *
 * @generate-class-entries
 */

namespace Kinetis {
    /**
     * Accessor to allow global access to the event loop.
     */
    final class EventLoop
    {
        private static \Kinetis\EventLoop\Driver $driver;

        /**
         * Sets the driver to be used as the global event loop.
         */
        public static function setDriver(\Kinetis\EventLoop\Driver $driver): void {}

        /**
         * Queue a microtask.
         */
        public static function queue(\Closure $closure, mixed ...$args): void {}

        /**
         * Defer the execution of a callback.
         */
        public static function defer(\Closure $closure): string {}

        /**
         * Delay the execution of a callback.
         */
        public static function delay(float $delay, \Closure $closure): string {}

        /**
         * Repeatedly execute a callback.
         */
        public static function repeat(float $interval, \Closure $closure): string {}

        /**
         * Execute a callback when a stream resource becomes readable or is closed for reading.
         *
         * @param resource $stream
         */
        public static function onReadable(mixed $stream, \Closure $closure): string {}

        /**
         * Execute a callback when a stream resource becomes writable or is closed for writing.
         *
         * @param resource $stream
         */
        public static function onWritable(mixed $stream, \Closure $closure): string {}

        /**
         * Execute a callback when a signal is received.
         */
        public static function onSignal(int $signal, \Closure $closure): string {}

        public static function enable(string $callbackId): string {}

        public static function disable(string $callbackId): string {}

        public static function cancel(string $callbackId): void {}

        public static function reference(string $callbackId): string {}

        public static function unreference(string $callbackId): string {}

        public static function setErrorHandler(?\Closure $errorHandler): void {}

        public static function getErrorHandler(): ?\Closure {}

        /** @return string[] */
        public static function getIdentifiers(): array {}

        public static function getType(string $callbackId): \Kinetis\EventLoop\CallbackType {}

        public static function isEnabled(string $callbackId): bool {}

        public static function isReferenced(string $callbackId): bool {}

        /**
         * Retrieve the event loop driver that is in scope.
         */
        public static function getDriver(): \Kinetis\EventLoop\Driver {}

        /**
         * Returns an object used to suspend and resume execution of the current fiber or {main}.
         */
        public static function getSuspension(): \Kinetis\EventLoop\Suspension {}

        /**
         * Run the event loop.
         */
        public static function run(): void {}

        private function __construct() {}
    }
}

namespace Kinetis\EventLoop {
    enum CallbackType
    {
        case Defer;
        case Delay;
        case Repeat;
        case Readable;
        case Writable;
        case Signal;
    }

    /**
     * The driver MUST run in its own fiber and execute callbacks in a separate fiber.
     */
    interface Driver
    {
        public function run(): void;

        public function stop(): void;

        public function getSuspension(): Suspension;

        public function isRunning(): bool;

        public function queue(\Closure $closure, mixed ...$args): void;

        public function defer(\Closure $closure): string;

        public function delay(float $delay, \Closure $closure): string;

        public function repeat(float $interval, \Closure $closure): string;

        /** @param resource $stream */
        public function onReadable(mixed $stream, \Closure $closure): string;

        /** @param resource $stream */
        public function onWritable(mixed $stream, \Closure $closure): string;

        public function onSignal(int $signal, \Closure $closure): string;

        public function enable(string $callbackId): string;

        public function cancel(string $callbackId): void;

        public function disable(string $callbackId): string;

        public function reference(string $callbackId): string;

        public function unreference(string $callbackId): string;

        public function setErrorHandler(?\Closure $errorHandler): void;

        public function getErrorHandler(): ?\Closure;

        public function getHandle(): mixed;

        /** @return string[] */
        public function getIdentifiers(): array;

        public function getType(string $callbackId): CallbackType;

        public function isEnabled(string $callbackId): bool;

        public function isReferenced(string $callbackId): bool;

        public function __debugInfo(): array;
    }

    /**
     * @template T
     */
    interface Suspension
    {
        public function resume(mixed $value = null): void;

        public function suspend(): mixed;

        public function throw(\Throwable $throwable): void;
    }

    final class InvalidCallbackError extends \Error
    {
        /** @var int */
        public const E_NONNULL_RETURN = 1;

        /** @var int */
        public const E_INVALID_IDENTIFIER = 2;

        public static function nonNullReturn(string $callbackId, \Closure $closure): InvalidCallbackError {}

        public static function invalidIdentifier(string $callbackId): InvalidCallbackError {}

        private readonly string $rawMessage;

        private readonly string $callbackId;

        private array $info = [];

        private function __construct(string $callbackId, int $code, string $message) {}

        public function getCallbackId(): string {}

        public function addInfo(string $key, string $message): void {}
    }

    final class UncaughtThrowable extends \Error
    {
        public static function throwingCallback(\Closure $closure, \Throwable $previous): UncaughtThrowable {}

        public static function throwingErrorHandler(\Closure $closure, \Throwable $previous): UncaughtThrowable {}

        private function __construct(string $message, \Closure $closure, \Throwable $previous) {}
    }

    /**
     * MUST be thrown if a feature is not supported by the system.
     */
    final class UnsupportedFeatureException extends \Exception
    {
    }

    /**
     * Fiber local storage.
     *
     * @template T
     */
    final class FiberLocal
    {
        private static ?\Fiber $mainFiber = null;

        private static ?\WeakMap $localStorage = null;

        public static function clear(): void {}

        private readonly \Closure $initializer;

        public function __construct(\Closure $initializer) {}

        public function set(mixed $value): void {}

        public function unset(): void {}

        public function get(): mixed {}
    }

    final class DriverFactory
    {
        public function create(): Driver {}
    }
}

namespace Kinetis\EventLoop\Internal {
    /**
     * Native implementation of Revolt's AbstractDriver. Only the drivers
     * defined by the extension can extend it.
     *
     * @internal
     */
    abstract class AbstractDriver implements \Kinetis\EventLoop\Driver
    {
        public function __construct() {}

        public function run(): void {}

        public function stop(): void {}

        public function isRunning(): bool {}

        public function queue(\Closure $closure, mixed ...$args): void {}

        public function defer(\Closure $closure): string {}

        public function delay(float $delay, \Closure $closure): string {}

        public function repeat(float $interval, \Closure $closure): string {}

        /** @param resource $stream */
        public function onReadable(mixed $stream, \Closure $closure): string {}

        /** @param resource $stream */
        public function onWritable($stream, \Closure $closure): string {}

        public function onSignal(int $signal, \Closure $closure): string {}

        public function enable(string $callbackId): string {}

        public function cancel(string $callbackId): void {}

        public function disable(string $callbackId): string {}

        public function reference(string $callbackId): string {}

        public function unreference(string $callbackId): string {}

        public function getSuspension(): \Kinetis\EventLoop\Suspension {}

        public function setErrorHandler(?\Closure $errorHandler): void {}

        public function getErrorHandler(): ?\Closure {}

        public function __debugInfo(): array {}

        /** @return string[] */
        public function getIdentifiers(): array {}

        public function getType(string $callbackId): \Kinetis\EventLoop\CallbackType {}

        public function isEnabled(string $callbackId): bool {}

        public function isReferenced(string $callbackId): bool {}

        final public function __serialize(): never {}

        final public function __unserialize(array $data): never {}
    }

    /**
     * @internal
     *
     * @template T
     * @not-serializable
     */
    final class DriverSuspension implements \Kinetis\EventLoop\Suspension
    {
        public function resume(mixed $value = null): void {}

        public function suspend(): mixed {}

        public function throw(\Throwable $throwable): void {}

        private static function resumeFiber(\Fiber $fiber, mixed $value): void {}

        private static function throwIntoFiber(\Fiber $fiber, \Throwable $throwable): void {}
    }

    /**
     * State of a fiber invoking callbacks and microtasks (not part of
     * revolt/event-loop). Keeps the callback being invoked visible to the
     * cycle collector while the fiber is suspended.
     *
     * @internal
     * @not-serializable
     */
    final class CallbackFiber
    {
        private function run(): void {}

        /** Body of the fiber running the error handler (see AbstractDriver::error()). */
        private function runErrorHandler(): void {}

        /** TracingDriver's wrapper of defer() and delay() callbacks. */
        private function invokeWrapped(mixed ...$args): mixed {}

        /** StreamSelectDriver's error handler for stream_select() warnings. */
        private function handleStreamSelectError(int $errno, string $message, mixed ...$args): void {}

        /** Function of the placeholder fiber standing for {main} in FiberLocal. */
        private static function mainFiber(): void {}

        private static function throwSignalRegistrationError(int $errno, string $errstr, mixed ...$args): bool {}

        private static function ignoreError(mixed ...$args): bool {}
    }
}

namespace Kinetis\EventLoop\Driver {
    /**
     * Driver backed by the extension's native I/O multiplexer
     * (epoll, kqueue, poll or select). Not part of revolt/event-loop.
     */
    final class NativeDriver extends \Kinetis\EventLoop\Internal\AbstractDriver
    {
        public static function isSupported(): bool {}

        public function __construct() {}

        /** Name of the I/O backend in use: "epoll", "kqueue", "poll" or "select". */
        public function getBackend(): string {}

        public function getHandle(): mixed {}
    }

    final class StreamSelectDriver extends \Kinetis\EventLoop\Internal\AbstractDriver
    {
        public function __construct() {}

        /**
         * @throws \Kinetis\EventLoop\UnsupportedFeatureException If the pcntl extension is not available.
         */
        public function onSignal(int $signal, \Closure $closure): string {}

        public function getHandle(): mixed {}

        public function __destruct() {}

        private function handleSignal(int $signal, mixed ...$args): void {}
    }

    /** Provided for API compatibility; the extension does not implement it. */
    final class EvDriver extends \Kinetis\EventLoop\Internal\AbstractDriver
    {
        public static function isSupported(): bool {}

        public function __construct() {}

        /** @implementation-alias Kinetis\EventLoop\Driver\NativeDriver::getHandle */
        public function getHandle(): mixed {}
    }

    /** Provided for API compatibility; the extension does not implement it. */
    final class EventDriver extends \Kinetis\EventLoop\Internal\AbstractDriver
    {
        public static function isSupported(): bool {}

        public function __construct() {}

        /** @implementation-alias Kinetis\EventLoop\Driver\NativeDriver::getHandle */
        public function getHandle(): mixed {}
    }

    /** Provided for API compatibility; the extension does not implement it. */
    final class UvDriver extends \Kinetis\EventLoop\Internal\AbstractDriver
    {
        public static function isSupported(): bool {}

        public function __construct() {}

        /** @implementation-alias Kinetis\EventLoop\Driver\NativeDriver::getHandle */
        public function getHandle(): mixed {}
    }

    /** Provided for API compatibility; the extension does not implement it. */
    final class IoPollDriver extends \Kinetis\EventLoop\Internal\AbstractDriver
    {
        public static function isSupported(): bool {}

        public function __construct() {}

        /** @implementation-alias Kinetis\EventLoop\Driver\NativeDriver::getHandle */
        public function getHandle(): mixed {}
    }

    final class TracingDriver implements \Kinetis\EventLoop\Driver
    {
        public function __construct(\Kinetis\EventLoop\Driver $driver) {}

        public function run(): void {}

        public function stop(): void {}

        public function getSuspension(): \Kinetis\EventLoop\Suspension {}

        public function isRunning(): bool {}

        public function defer(\Closure $closure): string {}

        public function delay(float $delay, \Closure $closure): string {}

        public function repeat(float $interval, \Closure $closure): string {}

        /** @param resource $stream */
        public function onReadable(mixed $stream, \Closure $closure): string {}

        /** @param resource $stream */
        public function onWritable(mixed $stream, \Closure $closure): string {}

        public function onSignal(int $signal, \Closure $closure): string {}

        public function enable(string $callbackId): string {}

        public function cancel(string $callbackId): void {}

        public function disable(string $callbackId): string {}

        public function reference(string $callbackId): string {}

        public function unreference(string $callbackId): string {}

        public function setErrorHandler(?\Closure $errorHandler): void {}

        public function getErrorHandler(): ?\Closure {}

        public function getHandle(): mixed {}

        public function dump(): string {}

        /** @return string[] */
        public function getIdentifiers(): array {}

        public function getType(string $callbackId): \Kinetis\EventLoop\CallbackType {}

        public function isEnabled(string $callbackId): bool {}

        public function isReferenced(string $callbackId): bool {}

        public function __debugInfo(): array {}

        public function queue(\Closure $closure, mixed ...$args): void {}
    }
}
