--TEST--
InvalidCallbackError: identifier, codes, addInfo(), factories and its closed constructor
--EXTENSIONS--
kinetis_eventloop
--FILE--
<?php

use Kinetis\EventLoop;
use Kinetis\EventLoop\InvalidCallbackError;

printf("E_NONNULL_RETURN=%d E_INVALID_IDENTIFIER=%d\n", InvalidCallbackError::E_NONNULL_RETURN, InvalidCallbackError::E_INVALID_IDENTIFIER);

try {
    EventLoop::reference('cb-404');
} catch (InvalidCallbackError $error) {
}

var_dump($error instanceof \Error);
var_dump($error->getCallbackId(), $error->getCode() === InvalidCallbackError::E_INVALID_IDENTIFIER);

$error->addInfo('Registered at', 'main.php:3');
$error->addInfo('Cancelled at', 'main.php:9');
echo json_encode($error->getMessage()), "\n";

$made = InvalidCallbackError::invalidIdentifier('cb-made');
var_dump($made->getCallbackId(), $made->getMessage(), $made->getCode());

$callback = function () { return 'not null'; };
$returned = InvalidCallbackError::nonNullReturn('cb-ret', $callback);
var_dump($returned->getCallbackId(), $returned->getCode() === InvalidCallbackError::E_NONNULL_RETURN);
echo $returned->getMessage(), "\n";

try {
    new InvalidCallbackError('cb', 2, 'message');
} catch (\Error $e) {
    echo $e::class, ': ', $e->getMessage(), "\n";
}

$class = new ReflectionClass(InvalidCallbackError::class);
printf("final=%s private constructor=%s\n", json_encode($class->isFinal()), json_encode($class->getConstructor()->isPrivate()));

?>
--EXPECTF--
E_NONNULL_RETURN=1 E_INVALID_IDENTIFIER=2
bool(true)
string(6) "cb-404"
bool(true)
"Invalid callback identifier cb-404\r\n\r\nRegistered at: main.php:3\r\n\r\nCancelled at: main.php:9"
string(7) "cb-made"
string(35) "Invalid callback identifier cb-made"
int(2)
string(6) "cb-ret"
bool(true)
Non-null return value received from callback {closure%S} defined in %s004_invalid_callback_error_api.php:%d
Error: Call to private Kinetis\EventLoop\InvalidCallbackError::__construct() from global scope
final=true private constructor=true
