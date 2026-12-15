#!/bin/sh
# Packages a built kinetis_eventloop.so as a PIE pre-packaged binary for the PHP that
# runs this script, and checks with PIE's own code that PIE would select it.
#
#   sh .github/scripts/package-binary.sh <path/to/kinetis_eventloop.so> <tag> <out-dir>
#
# The archive is named the way PIE's PrePackagedBinaryAssetName builds names
# (docs/extension-maintainers.md, "pre-packaged-binary", in php/pie):
#
#   php_kinetis_eventloop-{tag}_php{X.Y}-{arch}-{os}-{libc}[-debug][-zts].zip
#
# {tag} is the Git tag as is (v1.0.0): PIE uses the package's pretty version,
# which for a tag is the tag name, both in the asset name and to look up the
# release (GET /repos/{owner}/{repo}/releases/tags/{version}). kinetis_eventloop.so is at
# the root of the archive, where PIE's UnixBuild looks for {extension}.so.
#
# The name is derived from the PHP running the script, then checked against
# PIE (pie.phar, PIE_VERSION) on the same PHP: composer.json's download-url-method
# must put pre-packaged-binary first, PIE's candidate names for this platform
# must contain the archive name, and PIE's pre-packaged-binary build step must
# find kinetis_eventloop.so in the extracted archive. The extension's version must match
# the tag (v1.0.0 -> "1.0.0").
set -eu

SO="$1"
TAG="$2"
OUT="$3"
SRC="$(cd "$(dirname "$0")/../.." && pwd)"
PIE_VERSION="${PIE_VERSION:-1.6.4}"
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

[ "$(basename "$SO")" = kinetis_eventloop.so ] || { echo "expected a file named kinetis_eventloop.so, got $SO" >&2; exit 1; }

php_minor=$(php -n -r 'echo PHP_MAJOR_VERSION, ".", PHP_MINOR_VERSION;')
zts=$(php -n -r 'echo PHP_ZTS ? "-zts" : "";')
debug=$(php -n -r 'echo PHP_DEBUG ? "-debug" : "";')
case "$(uname -m)" in
    x86_64 | amd64) arch=x86_64 ;;
    aarch64 | arm64) arch=arm64 ;;
    *) echo "unsupported architecture: $(uname -m)" >&2; exit 1 ;;
esac
case "$(uname -s)" in
    Linux) os=linux ;;
    Darwin) os=darwin ;;
    *) echo "unsupported OS: $(uname -s)" >&2; exit 1 ;;
esac
# Same detection as PIE's LibcFlavour::detect().
if command -v otool >/dev/null 2>&1; then
    libc=bsdlibc
elif ldd "$(command -v ls)" 2>&1 | grep -q musl; then
    libc=musl
else
    libc=glibc
fi
name="php_kinetis_eventloop-${TAG}_php${php_minor}-${arch}-${os}-${libc}${debug}${zts}.zip"

version=$(php -n -d extension="$SO" -r 'echo phpversion("kinetis_eventloop");')
if [ "v$version" != "$TAG" ]; then
    echo "tag $TAG does not match the extension version $version (PHP_KINETIS_EVENTLOOP_VERSION in php_kinetis_eventloop.h)" >&2
    exit 1
fi

mkdir -p "$OUT"
rm -f "$OUT/$name"
zip -j -X -q "$OUT/$name" "$SO"
mkdir "$WORK/extracted"
unzip -q "$OUT/$name" -d "$WORK/extracted"

if [ ! -f "$WORK/pie.phar" ]; then
    curl -fsSL -o "$WORK/pie.phar" "https://github.com/php/pie/releases/download/${PIE_VERSION}/pie.phar"
fi
cat >"$WORK/check.php" <<'PHP'
<?php
declare(strict_types=1);

use Composer\IO\NullIO;
use Composer\Package\Loader\ArrayLoader;
use Php\Pie\Building\UnixBuild;
use Php\Pie\DependencyResolver\Package;
use Php\Pie\Downloading\DownloadedPackage;
use Php\Pie\Downloading\DownloadUrlMethod;
use Php\Pie\Platform\TargetPhp\PhpBinaryPath;
use Php\Pie\Platform\TargetPlatform;

[, $phar, $composerJson, $tag, $asset, $extracted] = $argv;
require "phar://$phar/vendor/autoload.php";

$config = json_decode(file_get_contents($composerJson), true, flags: JSON_THROW_ON_ERROR);
$config['version'] = $tag;
$composerPackage = (new ArrayLoader())->load($config);
$package = Package::fromComposerCompletePackage($composerPackage);
$platform = TargetPlatform::fromPhpBinaryPath(PhpBinaryPath::fromCurrentProcess(), null, null);

$methods = array_map(
    static fn (DownloadUrlMethod $m): string => $m->value,
    DownloadUrlMethod::possibleDownloadUrlMethodsForPackage($package, $platform),
);
echo 'download-url-method: ', implode(', ', $methods), "\n";
if ($methods[0] !== DownloadUrlMethod::PrePackagedBinary->value || !in_array(DownloadUrlMethod::ComposerDefaultDownload->value, $methods, true)) {
    fwrite(STDERR, "composer.json must list pre-packaged-binary first and composer-default as the fallback\n");
    exit(1);
}

$names = DownloadUrlMethod::PrePackagedBinary->possibleAssetNames($package, $platform);
echo "PIE candidate names for this PHP:\n  ", implode("\n  ", $names), "\n";
if (!in_array(strtolower($asset), $names, true)) {
    fwrite(STDERR, "PIE would not select $asset\n");
    exit(1);
}

DownloadUrlMethod::PrePackagedBinary->writeToComposerPackage($composerPackage);
$binary = (new UnixBuild())(DownloadedPackage::fromPackageAndExtractedPath($package, $extracted), $platform, [], new NullIO());
echo "PIE selects $asset and finds ", basename($binary->filePath), " (sha256 ", $binary->checksum, ")\n";
PHP
php "$WORK/check.php" "$WORK/pie.phar" "$SRC/composer.json" "$TAG" "$name" "$WORK/extracted"

php -n -d extension="$WORK/extracted/kinetis_eventloop.so" -r 'exit((new ReflectionClass(Kinetis\EventLoop::class))->isInternal() ? 0 : 1);'
case "$os" in
    linux) ldd "$WORK/extracted/kinetis_eventloop.so" || true ;;
    darwin) otool -L "$WORK/extracted/kinetis_eventloop.so" ;;
esac
if [ "$libc" = glibc ] && command -v objdump >/dev/null 2>&1; then
    echo "highest glibc symbol version: $(objdump -T "$WORK/extracted/kinetis_eventloop.so" | grep -o 'GLIBC_[0-9.]*' | sort -u -V | tail -1)"
fi
echo "packaged $OUT/$name"
