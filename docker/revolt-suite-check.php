<?php

/**
 * Judges a run of revolt/event-loop's PHPUnit suite (docker/revolt-suite.sh,
 * scripts/macos-test.sh) from its JUnit report:
 *
 *   php docker/revolt-suite-check.php <junit.xml> <phpunit exit status>
 *
 * The run passes when every failure or error is one of the KNOWN failures
 * below, with the message it is known for, and no KNOWN test that ran passed.
 * Anything else fails it: another failure or error, a known test failing
 * differently, a known test that passed ("the exception is no longer
 * needed"), PHPUnit crashing or leaving no report. Known tests the run did
 * not include (e.g. narrowed by --filter) are not judged.
 *
 * Why testLoopException is known to fail: revolt/event-loop's
 * DriverTest::testLoopException (test/Driver/DriverTest.php, v1.1.0) asserts
 * that the UncaughtThrowable message for a callback of a TracingDriver starts
 * with "Uncaught RuntimeException thrown in event loop callback
 * Revolt\EventLoop" (userland Revolt names its TracingDriver closure there).
 * The extension names its own internal wrapper,
 * Kinetis\EventLoop\Internal\CallbackFiber::invokeWrapped, and class aliases
 * (docker/revolt-aliases.php) cannot change message text. The behaviour is
 * otherwise the same; tests/077_uncaught_callback_message.phpt locks in the
 * extension's exact message.
 */

const KNOWN = [
    'Revolt\EventLoop\Driver\TracingDriverTest::testLoopException' => [
        "starts with \"Uncaught RuntimeException thrown in event loop callback Revolt\\EventLoop\"",
        'Uncaught RuntimeException thrown in event loop callback Kinetis\EventLoop\Internal\CallbackFiber::invokeWrapped; use Kinetis\EventLoop::setErrorHandler() to gracefully handle such exceptions: test',
    ],
    'Revolt\EventLoop\Driver\TracingNativeDriverTest::testLoopException' => [
        "starts with \"Uncaught RuntimeException thrown in event loop callback Revolt\\EventLoop\"",
        'Uncaught RuntimeException thrown in event loop callback Kinetis\EventLoop\Internal\CallbackFiber::invokeWrapped; use Kinetis\EventLoop::setErrorHandler() to gracefully handle such exceptions: test',
    ],
];

[, $file, $status] = $argv + [null, null, null];

function fail(string $message): never
{
    fwrite(STDERR, "revolt-suite-check: FAIL: $message\n");
    exit(1);
}

if ($file === null || $status === null) {
    fail('usage: revolt-suite-check.php <junit.xml> <phpunit exit status>');
}
// PHPUnit 9: 0 success, 1 failures, 2 errors. Anything else is a crash or a
// configuration problem, which the report cannot account for.
if (!in_array((int) $status, [0, 1, 2], true) || !ctype_digit((string) $status)) {
    fail("PHPUnit exited with status $status");
}
if (!is_file($file) || ($xml = @simplexml_load_file($file)) === false) {
    fail("no readable JUnit report at $file");
}

$ran = [];
$failed = [];
$cases = $xml->xpath('//testcase');
foreach ($cases as $case) {
    $id = (string) $case['class'] . '::' . (string) $case['name'];
    if ((string) $case['class'] === '') {
        $id = (string) $case['name']; // .phpt tests
    }
    $ran[$id] = true;
    foreach (['failure', 'error'] as $kind) {
        foreach ($case->{$kind} as $node) {
            $failed[$id][] = $kind . ': ' . (string) $node;
        }
    }
}
if ($ran === []) {
    fail("the JUnit report $file lists no test");
}
// The totals of the top-level suites must match the failure and error nodes
// found, so that a failure without its own test case cannot go unjudged.
$declared = 0;
foreach ($xml->xpath('/testsuites/testsuite') as $suite) {
    $declared += (int) $suite['failures'] + (int) $suite['errors'];
}
$found = array_sum(array_map('count', $failed));
if ($declared !== $found) {
    fail("the JUnit report declares $declared failure(s) and error(s) but lists $found");
}

$problems = [];
$accepted = [];
foreach ($failed as $id => $messages) {
    if (!isset(KNOWN[$id])) {
        $problems[] = "unexpected failure: $id\n    " . str_replace("\n", "\n    ", trim(implode("\n", $messages)));
        continue;
    }
    $text = implode("\n", $messages);
    foreach (KNOWN[$id] as $expected) {
        if (!str_contains($text, $expected)) {
            $problems[] = "known failure $id no longer fails as expected (missing: $expected)\n    " . str_replace("\n", "\n    ", trim($text));
            continue 2;
        }
    }
    if (count($messages) !== 1 || !str_starts_with($messages[0], 'failure: ')) {
        $kinds = array_map(static fn (string $m): string => strstr($m, ':', true), $messages);
        $problems[] = "known failure $id reported " . implode(', ', $kinds) . ' instead of one assertion failure';
        continue;
    }
    $accepted[] = $id;
}
foreach (array_keys(KNOWN) as $id) {
    if (isset($ran[$id]) && !isset($failed[$id])) {
        $problems[] = "known failure $id passed: the exception is no longer needed, remove it from docker/revolt-suite-check.php";
    }
}

printf("revolt-suite-check: %d test cases (%d distinct names) in the report, PHPUnit exit status %d\n", count($cases), count($ran), $status);
foreach ($accepted as $id) {
    echo "revolt-suite-check: known failure accepted: $id (message names Kinetis\\EventLoop\\Internal\\CallbackFiber::invokeWrapped)\n";
}
if ($problems !== []) {
    fail(count($problems) . " problem(s):\n  " . implode("\n  ", $problems));
}
if ((int) $status !== 0 && $accepted === []) {
    fail("PHPUnit exited with status $status but the report lists no failure");
}
echo "revolt-suite-check: OK\n";
