#!/bin/sh
# Installs the extension with PIE from a copy of this checkout (path
# repository), then checks that PHP loads it and that Kinetis\EventLoop is an
# internal class.
#   docker run --rm -v "$PWD":/src:ro kinetis-eventloop-base:8.5 sh /src/docker/pie-install.sh
set -eu
PIE_VERSION="${PIE_VERSION:-1.6.4}"

if ! command -v pie >/dev/null 2>&1; then
    curl -fsSL -o /usr/local/bin/pie "https://github.com/php/pie/releases/download/${PIE_VERSION}/pie.phar"
    chmod +x /usr/local/bin/pie
fi
pie --version

# PIE builds inside the package directory, so give it a writable copy.
rm -rf /work/kinetis-eventloop
cp -a /src /work/kinetis-eventloop
git config --global --add safe.directory /work/kinetis-eventloop

pie repository:add path /work/kinetis-eventloop
pie install --no-interaction 'kinetis/ext-eventloop:*@dev'

php -m | grep -x kinetis_eventloop
php -r 'var_dump((new ReflectionClass(Kinetis\EventLoop::class))->isInternal(), get_class(Kinetis\EventLoop::getDriver()), phpversion("kinetis_eventloop"));'
php --ri kinetis_eventloop
