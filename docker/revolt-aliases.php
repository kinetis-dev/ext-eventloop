<?php

/**
 * Test-only: makes the classes of the kinetis_eventloop extension available
 * under the Revolt\ names that revolt/event-loop's and amphp's test suites
 * use, as the kinetis/eventloop-revolt-bridge package does.
 *
 * Nothing is aliased until a Revolt\ class is first requested. Then every
 * class, interface and enum the extension registers is aliased at once,
 * Kinetis\X to Revolt\X (the extension reports them, no list is kept here).
 * Aliasing only the requested class is not enough: PHP does not autoload
 * for type checks, so a parameter or property typed Revolt\EventLoop\Driver
 * would reject a NativeDriver created as Revolt\...\NativeDriver until the
 * Driver interface had been requested by name. An alias is the same class
 * (instanceof, catch, type declarations, and the final classes and the enum
 * keep working), unlike a subclass.
 *
 * The suites load this file through their autoloader (autoload "files",
 * see docker/revolt-suite.sh and docker/amphp-suite.sh). The extension's
 * own .phpt tests never load it.
 */

spl_autoload_register(static function (string $class): void {
    static $aliased = false;

    if ($aliased || strncmp($class, 'Revolt\\', 7) !== 0 || !extension_loaded('kinetis_eventloop')) {
        return;
    }
    $aliased = true;

    foreach ((new ReflectionExtension('kinetis_eventloop'))->getClassNames() as $target) {
        if (strncmp($target, 'Kinetis\\', 8) === 0) {
            class_alias($target, 'Revolt\\' . substr($target, 8));
        }
    }
}, true, true);
