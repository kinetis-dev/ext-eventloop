<?php

/**
 * Prints the public API of revolt/event-loop 1.x (classes, constants and
 * public/protected method signatures) in a normalized form.
 *
 * $inspect is the namespace whose classes are printed: Revolt for the
 * userland package, Kinetis (the default) for the kinetis_eventloop
 * extension. Names under it are printed under $printAs (default: $inspect),
 * so that docker/api-diff.sh can diff the extension ($inspect = Kinetis,
 * $printAs = Revolt) against the userland package. A name that is already
 * under $printAs before the mapping is reported, so the mapping cannot hide
 * one. Both may be set before including this file, or passed as arguments:
 *
 *   php tests/revolt/api-signature.php [inspect [print-as]]
 *
 * tests/038_api_signature.phpt embeds the output for the extension, which is
 * the one of revolt/event-loop v1.1.0 under Kinetis\.
 *
 * Protected methods are not printed: the only ones are the extension points
 * of the @internal AbstractDriver, which the extension does not expose.
 *
 * "self" return types are printed as the declaring class name, as
 * gen_stub.php requires internal classes to spell out the class name.
 */

$inspect ??= $argv[1] ?? 'Kinetis';
$printAs ??= $argv[2] ?? $inspect;

$classes = array_map(fn (string $suffix): string => $inspect . $suffix, [
    '\EventLoop',
    '\EventLoop\CallbackType',
    '\EventLoop\Driver',
    '\EventLoop\DriverFactory',
    '\EventLoop\FiberLocal',
    '\EventLoop\InvalidCallbackError',
    '\EventLoop\Suspension',
    '\EventLoop\UncaughtThrowable',
    '\EventLoop\UnsupportedFeatureException',
    '\EventLoop\Driver\StreamSelectDriver',
    '\EventLoop\Driver\TracingDriver',
]);

ob_start(static function (string $out) use ($inspect, $printAs): string {
    if ($inspect === $printAs) {
        return $out;
    }
    $lines = explode("\n", $out);
    foreach ($lines as $i => $line) {
        if (preg_match('/(?<![\\w\\\\])' . preg_quote($printAs . '\\', '/') . '/', $line)) {
            $lines[$i] = "UNMAPPED NAME (already under $printAs\\): $line";
        } else {
            $lines[$i] = preg_replace('/(?<![\\w\\\\])' . preg_quote($inspect . '\\', '/') . '/', $printAs . '\\', $line);
        }
    }
    return implode("\n", $lines);
});

function api_type(?ReflectionType $type, ReflectionClass $class): string
{
    if ($type === null) {
        return '';
    }

    $name = (string) $type;

    return preg_replace('/\bself\b/', $class->getName(), $name);
}

foreach ($classes as $name) {
    $class = new ReflectionClass($name);

    $kind = $class->isInterface() ? 'interface' : ($class->isEnum() ? 'enum' : 'class');
    $modifiers = implode(' ', array_filter([
        $class->isFinal() ? 'final' : '',
        $class->isAbstract() && !$class->isInterface() ? 'abstract' : '',
    ]));

    echo trim("$modifiers $kind"), ' ', $class->getName();
    if ($parent = $class->getParentClass()) {
        echo ' extends ', $parent->getName();
    }
    $interfaces = $class->getInterfaceNames();
    sort($interfaces);
    $interfaces = array_diff($interfaces, ['UnitEnum', 'Stringable', 'Throwable']);
    if ($interfaces) {
        echo ' implements ', implode(', ', $interfaces);
    }
    echo "\n";

    $constants = $class->getReflectionConstants();
    usort($constants, fn ($a, $b) => strcmp($a->getName(), $b->getName()));
    foreach ($constants as $constant) {
        if ($constant->getDeclaringClass()->getName() !== $class->getName() || !$constant->isPublic()) {
            continue;
        }
        if ($class->isEnum()) {
            echo "  case ", $constant->getName(), "\n";
        } else {
            echo "  const ", $constant->getName(), ' = ', var_export($constant->getValue(), true), "\n";
        }
    }

    $methods = $class->getMethods();
    usort($methods, fn ($a, $b) => strcmp($a->getName(), $b->getName()));
    foreach ($methods as $method) {
        if ($method->isProtected() || ($method->isPrivate() && !$method->isConstructor())) {
            continue;
        }
        if ($method->getDeclaringClass()->isInternal() && !str_starts_with($method->getDeclaringClass()->getName(), $inspect . '\\')) {
            continue; // methods inherited from \Error, \Exception or enums
        }

        $params = [];
        foreach ($method->getParameters() as $param) {
            $p = api_type($param->getType(), $class);
            $p .= ($p !== '' ? ' ' : '') . ($param->isPassedByReference() ? '&' : '') . ($param->isVariadic() ? '...' : '') . '$' . $param->getName();
            if ($param->isDefaultValueAvailable()) {
                $p .= ' = ' . var_export($param->getDefaultValue(), true);
            }
            $params[] = $p;
        }

        $modifiers = implode(' ', array_filter([
            $method->isFinal() && !$class->isFinal() ? 'final' : '',
            $method->isAbstract() && !$class->isInterface() ? 'abstract' : '',
            $method->isPublic() ? 'public' : ($method->isProtected() ? 'protected' : 'private'),
            $method->isStatic() ? 'static' : '',
        ]));

        $return = api_type($method->getReturnType(), $class);

        echo "  $modifiers function ", $method->getName(), '(', implode(', ', $params), ')', $return !== '' ? ": $return" : '', "\n";
    }
}

ob_end_flush();
