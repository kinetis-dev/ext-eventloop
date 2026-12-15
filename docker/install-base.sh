#!/bin/sh
# Installs the toolchain shared by every image: phpize build dependencies,
# pcntl/posix/sockets (needed by the Revolt and amphp test suites), mbstring
# where the image lacks it (PHPUnit), git, unzip and Composer. Used by
# docker/Dockerfile and docker/run.sh.
set -eux
apt-get update
# The official PHP 8.6 images are built without mbstring, which PHPUnit needs.
MBSTRING_DEPS=
php -m | grep -qx mbstring || MBSTRING_DEPS=libonig-dev
apt-get install -y --no-install-recommends git unzip procps ca-certificates curl $PHPIZE_DEPS $MBSTRING_DEPS
rm -rf /var/lib/apt/lists/*
docker-php-ext-install -j"$(nproc)" pcntl posix sockets
if [ -n "$MBSTRING_DEPS" ]; then
    docker-php-ext-install -j"$(nproc)" mbstring
fi
if ! command -v composer >/dev/null 2>&1; then
    curl -fsSL https://getcomposer.org/installer -o /tmp/composer-setup.php
    php /tmp/composer-setup.php --install-dir=/usr/local/bin --filename=composer
    rm /tmp/composer-setup.php
fi
