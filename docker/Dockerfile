# Reproducible build/test environment for the kinetis_eventloop extension.
#
#   docker build -f docker/Dockerfile --build-arg PHP_IMAGE=php:8.5-cli -t kinetis-eventloop:8.5 .
#   docker run --rm kinetis-eventloop:8.5 php -m        # lists "kinetis_eventloop"
#
# Stages:
#   base  - PHP with phpize toolchain, pcntl, posix, git, unzip and Composer
#   ext   - base + this extension built, installed and enabled
#   pie   - base + PIE (installs the extension the way users do)
#   debug - PHP rebuilt with --enable-debug (reports leaks, checks engine
#           assertions); see docker/build-debug-php.sh
#
# PHP 8.6: php:8.6-cli is ZTS (docker-library/php#1686); use php:8.6-nts for
# an NTS image and php:8.6-zts for ZTS.

ARG PHP_IMAGE=php:8.5-cli

FROM ${PHP_IMAGE} AS base
COPY docker/install-base.sh /usr/local/bin/kinetis-eventloop-install-base
RUN sh /usr/local/bin/kinetis-eventloop-install-base
ENV COMPOSER_ALLOW_SUPERUSER=1
WORKDIR /work

FROM base AS ext
COPY . /usr/src/kinetis-eventloop
RUN sh /usr/src/kinetis-eventloop/docker/build-ext.sh /usr/src/kinetis-eventloop /tmp/kinetis-eventloop-build

FROM base AS pie
ARG PIE_VERSION=1.6.4
RUN set -eux; \
    curl -fsSL -o /usr/local/bin/pie "https://github.com/php/pie/releases/download/${PIE_VERSION}/pie.phar"; \
    chmod +x /usr/local/bin/pie

FROM ${PHP_IMAGE} AS debug
COPY docker/build-debug-php.sh /usr/local/bin/kinetis-eventloop-build-debug-php
RUN sh /usr/local/bin/kinetis-eventloop-build-debug-php
ENV COMPOSER_ALLOW_SUPERUSER=1
WORKDIR /work
