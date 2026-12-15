#!/bin/sh
# Runs the whole verification matrix from the host (needs the base images
# kinetis-eventloop-base:8.4, :8.5, :8.5-zts, :8.5-debug, :8.6, :8.6-zts and
# :8.6-debug, see docker/Dockerfile, compose.yaml and docker/build-debug-php.sh).
# Logs go to the directory given as first argument (default: ./verify-logs);
# a summary is printed at the end.
#
#   sh docker/verify-all.sh /tmp/kinetis-eventloop-verify
set -u
OUT="${1:-verify-logs}"
mkdir -p "$OUT"
: > "$OUT/exit.txt"

run() {
    name=$1
    image=$2
    envs=$3
    shift 3
    # shellcheck disable=SC2086
    docker run --rm $envs -v "$PWD":/src:ro -v kinetis-eventloop-composer-cache:/root/.cache/composer "$image" sh -c "$*" > "$OUT/$name.log" 2>&1
    echo "$name exit=$?" >> "$OUT/exit.txt"
}

for v in 8.4 8.5 8.5-zts 8.5-debug 8.6 8.6-zts 8.6-debug; do
    run "phpt-$v" "kinetis-eventloop-base:$v" "" "sh /src/docker/test.sh" &
done
wait

for v in 8.4 8.5 8.5-zts 8.5-debug 8.6 8.6-zts 8.6-debug; do
    run "revolt-$v" "kinetis-eventloop-base:$v" "" "sh /src/docker/revolt-suite.sh" &
done
wait

for v in 8.4 8.5 8.5-debug 8.6 8.6-zts 8.6-debug; do
    run "amp-$v" "kinetis-eventloop-base:$v" "" "sh /src/docker/amphp-suite.sh amp" &
    run "byte-stream-$v" "kinetis-eventloop-base:$v" "" "sh /src/docker/amphp-suite.sh byte-stream" &
done
wait

for b in poll select; do
    run "revolt-8.5-$b" "kinetis-eventloop-base:8.5" "-e KINETIS_EVENTLOOP_NATIVE_BACKEND=$b" \
        "sh /src/docker/revolt-suite.sh --filter 'NativeDriverTest|EventLoopTest|FiberLocalTest'" &
    run "phpt-8.5-$b" "kinetis-eventloop-base:8.5" "-e KINETIS_EVENTLOOP_NATIVE_BACKEND=$b" "sh /src/docker/test.sh" &
done
run "api-diff-8.4" "kinetis-eventloop-base:8.4" "" "sh /src/docker/api-diff.sh" &
run "api-diff-8.5" "kinetis-eventloop-base:8.5" "" "sh /src/docker/api-diff.sh" &
for v in 8.6 8.6-zts 8.6-debug; do
    run "api-diff-$v" "kinetis-eventloop-base:$v" "" "sh /src/docker/api-diff.sh" &
done
wait

run "pie-8.4" "kinetis-eventloop-base:8.4" "" "sh /src/docker/pie-install.sh" &
run "pie-8.5" "kinetis-eventloop-base:8.5" "" "sh /src/docker/pie-install.sh" &
for v in 8.6 8.6-zts 8.6-debug; do
    run "pie-$v" "kinetis-eventloop-base:$v" "" "sh /src/docker/pie-install.sh" &
done
wait

echo "== Summary (logs in $OUT)"
for log in "$OUT"/*.log; do
    name=$(basename "$log" .log)
    printf '%-20s %-8s %s\n' "$name" "$(grep "^$name exit=" "$OUT/exit.txt" | cut -d= -f2)" \
        "$(grep -E '^Tests (failed|passed)|^Tests:|^OK \(|identical|Extension is enabled|FAILURES|ERRORS|Assertion|Segmentation|leaked' "$log" | tr -s ' ' | paste -sd ';' -)"
done
