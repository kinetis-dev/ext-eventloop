--TEST--
Public API (reflection) is revolt/event-loop v1.1.0's under the Kinetis\ namespace
--EXTENSIONS--
kinetis_eventloop
--FILE--
<?php

require __DIR__ . '/revolt/api-signature.php';

?>
--EXPECT--
final class Kinetis\EventLoop
  private function __construct()
  public static function cancel(string $callbackId): void
  public static function defer(Closure $closure): string
  public static function delay(float $delay, Closure $closure): string
  public static function disable(string $callbackId): string
  public static function enable(string $callbackId): string
  public static function getDriver(): Kinetis\EventLoop\Driver
  public static function getErrorHandler(): ?Closure
  public static function getIdentifiers(): array
  public static function getSuspension(): Kinetis\EventLoop\Suspension
  public static function getType(string $callbackId): Kinetis\EventLoop\CallbackType
  public static function isEnabled(string $callbackId): bool
  public static function isReferenced(string $callbackId): bool
  public static function onReadable(mixed $stream, Closure $closure): string
  public static function onSignal(int $signal, Closure $closure): string
  public static function onWritable(mixed $stream, Closure $closure): string
  public static function queue(Closure $closure, mixed ...$args): void
  public static function reference(string $callbackId): string
  public static function repeat(float $interval, Closure $closure): string
  public static function run(): void
  public static function setDriver(Kinetis\EventLoop\Driver $driver): void
  public static function setErrorHandler(?Closure $errorHandler): void
  public static function unreference(string $callbackId): string
final enum Kinetis\EventLoop\CallbackType
  case Defer
  case Delay
  case Readable
  case Repeat
  case Signal
  case Writable
  public static function cases(): array
interface Kinetis\EventLoop\Driver
  public function __debugInfo(): array
  public function cancel(string $callbackId): void
  public function defer(Closure $closure): string
  public function delay(float $delay, Closure $closure): string
  public function disable(string $callbackId): string
  public function enable(string $callbackId): string
  public function getErrorHandler(): ?Closure
  public function getHandle(): mixed
  public function getIdentifiers(): array
  public function getSuspension(): Kinetis\EventLoop\Suspension
  public function getType(string $callbackId): Kinetis\EventLoop\CallbackType
  public function isEnabled(string $callbackId): bool
  public function isReferenced(string $callbackId): bool
  public function isRunning(): bool
  public function onReadable(mixed $stream, Closure $closure): string
  public function onSignal(int $signal, Closure $closure): string
  public function onWritable(mixed $stream, Closure $closure): string
  public function queue(Closure $closure, mixed ...$args): void
  public function reference(string $callbackId): string
  public function repeat(float $interval, Closure $closure): string
  public function run(): void
  public function setErrorHandler(?Closure $errorHandler): void
  public function stop(): void
  public function unreference(string $callbackId): string
final class Kinetis\EventLoop\DriverFactory
  public function create(): Kinetis\EventLoop\Driver
final class Kinetis\EventLoop\FiberLocal
  public function __construct(Closure $initializer)
  public static function clear(): void
  public function get(): mixed
  public function set(mixed $value): void
  public function unset(): void
final class Kinetis\EventLoop\InvalidCallbackError extends Error
  const E_INVALID_IDENTIFIER = 2
  const E_NONNULL_RETURN = 1
  private function __construct(string $callbackId, int $code, string $message)
  public function addInfo(string $key, string $message): void
  public function getCallbackId(): string
  public static function invalidIdentifier(string $callbackId): Kinetis\EventLoop\InvalidCallbackError
  public static function nonNullReturn(string $callbackId, Closure $closure): Kinetis\EventLoop\InvalidCallbackError
interface Kinetis\EventLoop\Suspension
  public function resume(mixed $value = NULL): void
  public function suspend(): mixed
  public function throw(Throwable $throwable): void
final class Kinetis\EventLoop\UncaughtThrowable extends Error
  private function __construct(string $message, Closure $closure, Throwable $previous)
  public static function throwingCallback(Closure $closure, Throwable $previous): Kinetis\EventLoop\UncaughtThrowable
  public static function throwingErrorHandler(Closure $closure, Throwable $previous): Kinetis\EventLoop\UncaughtThrowable
final class Kinetis\EventLoop\UnsupportedFeatureException extends Exception
final class Kinetis\EventLoop\Driver\StreamSelectDriver extends Kinetis\EventLoop\Internal\AbstractDriver implements Kinetis\EventLoop\Driver
  public function __construct()
  public function __debugInfo(): array
  public function __destruct()
  public function __serialize(): never
  public function __unserialize(array $data): never
  public function cancel(string $callbackId): void
  public function defer(Closure $closure): string
  public function delay(float $delay, Closure $closure): string
  public function disable(string $callbackId): string
  public function enable(string $callbackId): string
  public function getErrorHandler(): ?Closure
  public function getHandle(): mixed
  public function getIdentifiers(): array
  public function getSuspension(): Kinetis\EventLoop\Suspension
  public function getType(string $callbackId): Kinetis\EventLoop\CallbackType
  public function isEnabled(string $callbackId): bool
  public function isReferenced(string $callbackId): bool
  public function isRunning(): bool
  public function onReadable(mixed $stream, Closure $closure): string
  public function onSignal(int $signal, Closure $closure): string
  public function onWritable($stream, Closure $closure): string
  public function queue(Closure $closure, mixed ...$args): void
  public function reference(string $callbackId): string
  public function repeat(float $interval, Closure $closure): string
  public function run(): void
  public function setErrorHandler(?Closure $errorHandler): void
  public function stop(): void
  public function unreference(string $callbackId): string
final class Kinetis\EventLoop\Driver\TracingDriver implements Kinetis\EventLoop\Driver
  public function __construct(Kinetis\EventLoop\Driver $driver)
  public function __debugInfo(): array
  public function cancel(string $callbackId): void
  public function defer(Closure $closure): string
  public function delay(float $delay, Closure $closure): string
  public function disable(string $callbackId): string
  public function dump(): string
  public function enable(string $callbackId): string
  public function getErrorHandler(): ?Closure
  public function getHandle(): mixed
  public function getIdentifiers(): array
  public function getSuspension(): Kinetis\EventLoop\Suspension
  public function getType(string $callbackId): Kinetis\EventLoop\CallbackType
  public function isEnabled(string $callbackId): bool
  public function isReferenced(string $callbackId): bool
  public function isRunning(): bool
  public function onReadable(mixed $stream, Closure $closure): string
  public function onSignal(int $signal, Closure $closure): string
  public function onWritable(mixed $stream, Closure $closure): string
  public function queue(Closure $closure, mixed ...$args): void
  public function reference(string $callbackId): string
  public function repeat(float $interval, Closure $closure): string
  public function run(): void
  public function setErrorHandler(?Closure $errorHandler): void
  public function stop(): void
  public function unreference(string $callbackId): string
