#!/bin/sh
# Regenerates kinetis_eventloop_arginfo.h from kinetis_eventloop.stub.php with php-src's gen_stub.php.
# Usage (from the repository root):
#   docker run --rm -v "$PWD":/ext -w /ext php:8.5-cli-alpine sh docker/gen-stub.sh
set -eu
docker-php-source extract
php /usr/src/php/build/gen_stub.php --force-regeneration kinetis_eventloop.stub.php
