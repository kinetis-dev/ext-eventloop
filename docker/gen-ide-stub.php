<?php

/**
 * Generates stubs/kinetis_eventloop.php (IDE stub) from revolt/event-loop's sources:
 * declarations and docblocks are kept, method bodies, private members and
 * internal classes are dropped.
 *
 *   php docker/gen-ide-stub.php /path/to/revolt/event-loop/src v1.1.0 > stubs/kinetis_eventloop.php
 */

[$_, $src, $ref] = $argv + [null, null, 'unknown'];

$files = [
    'EventLoop.php',
    'EventLoop/CallbackType.php',
    'EventLoop/Driver.php',
    'EventLoop/DriverFactory.php',
    'EventLoop/FiberLocal.php',
    'EventLoop/InvalidCallbackError.php',
    'EventLoop/Suspension.php',
    'EventLoop/UncaughtThrowable.php',
    'EventLoop/UnsupportedFeatureException.php',
    'EventLoop/Driver/StreamSelectDriver.php',
    'EventLoop/Driver/TracingDriver.php',
];

function strip(string $code): string
{
    $tokens = token_get_all($code);
    $out = '';
    $count = count($tokens);

    for ($i = 0; $i < $count; $i++) {
        $t = $tokens[$i];
        $text = is_array($t) ? $t[1] : $t;

        if (is_array($t) && in_array($t[0], [T_OPEN_TAG, T_DECLARE], true)) {
            if ($t[0] === T_DECLARE) {
                while ($i < $count && $tokens[$i] !== ';') {
                    $i++;
                }
            }
            continue;
        }

        if (is_array($t) && $t[0] === T_USE && preg_match('/\bnamespace\b/', $out) && !preg_match('/\b(class|interface|enum)\b[^{]*\{[^}]*$/s', $out)) {
            // keep top-level imports
        }

        if (is_array($t) && $t[0] === T_FUNCTION) {
            // Copy the signature up to the body or ';'.
            $sig = '';
            for (; $i < $count; $i++) {
                $s = $tokens[$i];
                if ($s === '{' || $s === ';') {
                    break;
                }
                $sig .= is_array($s) ? $s[1] : $s;
            }
            $out .= $sig;
            if ($tokens[$i] === ';') {
                $out .= ';';
                continue;
            }
            $depth = 0;
            for (; $i < $count; $i++) {
                $s = $tokens[$i];
                if ($s === '{' || (is_array($s) && in_array($s[0], [T_CURLY_OPEN, T_DOLLAR_OPEN_CURLY_BRACES], true))) {
                    $depth++;
                } elseif ($s === '}') {
                    $depth--;
                    if ($depth === 0) {
                        break;
                    }
                }
            }
            $out .= '{}';
            continue;
        }

        $out .= $text;
    }

    return $out;
}

/** Drops private members (with their docblocks and attributes) and #[\Override]. */
function drop_private(string $code): string
{
    $code = preg_replace('/^\s*#\[\\\\Override\]\n/m', '', $code);
    // private/protected methods
    $code = preg_replace('/(\n[ \t]*\/\*\*(?:(?!\*\/).)*\*\/)?\n[ \t]*(?:final\s+)?(?:private|protected)(?:\s+static)?(?:\s+readonly)?\s+function\s+\w+\([^)]*\)[^{;]*(?:\{\}|;)/s', '', $code);
    // private properties
    $code = preg_replace('/(\n[ \t]*\/\*\*(?:(?!\*\/).)*\*\/)?\n[ \t]*private(?:\s+static)?(?:\s+readonly)?\s+[^;(]*\$\w+[^;]*;/s', '', $code);
    // promoted private constructor parameters
    $code = preg_replace('/private readonly (\\\\?\w+) (\$\w+)/', '$1 $2', $code);
    $code = preg_replace('/\{\}/', "{\n    }", $code);
    $code = preg_replace("/\n{3,}/", "\n\n", $code);

    return $code;
}

// The sources declare the Revolt\ namespace; the extension provides the same
// classes under Kinetis\, and reads KINETIS_EVENTLOOP_* environment variables.
ob_start(static fn (string $out): string => preg_replace(
    ['/\bnamespace Revolt\b/', '/(?<!\w)Revolt\\\\/', '/\bREVOLT_(?:LOOP_)?DRIVER\b/', '/\bREVOLT_/'],
    ['namespace Kinetis', 'Kinetis\\\\', 'KINETIS_EVENTLOOP_DRIVER', 'KINETIS_EVENTLOOP_'],
    $out,
));

echo "<?php\n\n";
echo "/**\n";
echo " * IDE stub for the kinetis_eventloop extension (kinetis/ext-eventloop).\n";
echo " *\n";
echo " * The extension provides the public API of revolt/event-loop $ref under the\n";
echo " * Kinetis\\ namespace; this file is generated from its sources (MIT License,\n";
echo " * Copyright (c) 2021-2023 Revolt (Aaron Piotrowski, Cees-Jan Kiewiet,\n";
echo " * Christian Lück, Niklas Keller and contributors)) by docker/gen-ide-stub.php.\n";
echo " * It is not executed: it only provides autocompletion.\n";
echo " */\n\n";

foreach ($files as $file) {
    $code = strip(file_get_contents("$src/$file"));
    $code = drop_private($code);
    $code = trim($code);
    // Braced namespaces, so several files fit in one stub.
    $code = preg_replace('/^namespace ([^;]+);/m', 'namespace $1 {', $code, 1) . "\n}\n";
    $code = preg_replace('/^\/\/ @codeCoverage\w+\n/m', '', $code);
    echo "// ", $file, "\n", $code, "\n";
}

echo <<<'PHP'
// Extension only (not part of revolt/event-loop)
namespace Kinetis\EventLoop\Driver {
    /**
     * Driver backed by the extension's native I/O multiplexer (epoll, kqueue,
     * poll or select). Kinetis\EventLoop\DriverFactory creates it by default.
     */
    final class NativeDriver extends \Kinetis\EventLoop\Internal\AbstractDriver
    {
        public static function isSupported(): bool {
        }

        public function __construct() {
        }

        /**
         * Name of the I/O backend in use: "epoll", "kqueue", "poll" or "select".
         * Can be forced with the KINETIS_EVENTLOOP_NATIVE_BACKEND environment variable.
         */
        public function getBackend(): string {
        }
    }
}

PHP;

ob_end_flush();
