#!/bin/sh
# Builds a debug (--enable-debug) PHP from the sources shipped with the
# official image into /usr/local, replacing the release build. Debug builds
# report leaked memory and check engine assertions, which catches reference
# counting mistakes in the extension.
#   docker run --name kinetis-eventloop-debug php:8.5-cli sh /src/docker/build-debug-php.sh
#   docker commit kinetis-eventloop-debug kinetis-eventloop-base:8.5-debug
set -eux
apt-get update
apt-get install -y --no-install-recommends git unzip procps ca-certificates curl $PHPIZE_DEPS \
    libxml2-dev libsqlite3-dev libonig-dev zlib1g-dev libssl-dev libcurl4-openssl-dev
docker-php-source extract
cd /usr/src/php
./configure --enable-debug --with-config-file-path=/usr/local/etc/php --with-config-file-scan-dir=/usr/local/etc/php/conf.d \
    --enable-mbstring --enable-pcntl --enable-sockets --with-openssl --with-curl --with-zlib >/dev/null
make -j"$(nproc)" >/dev/null
make install >/dev/null
# The release image enables extensions this build does not have.
rm -f /usr/local/etc/php/conf.d/docker-php-ext-*.ini
php -v
curl -fsSL https://getcomposer.org/installer -o /tmp/composer-setup.php
php /tmp/composer-setup.php --install-dir=/usr/local/bin --filename=composer
