#!/bin/sh
# CPU + OpenGL split-frame check on Mesa's software OpenGL (llvmpipe),
# headless, in the Linux image. Checks correctness only: llvmpipe runs
# on the CPU, so it says nothing about real GPU speed.
#
#   docker/gl-test.sh               # results only
#   OUT=/some/dir docker/gl-test.sh # also saves cpu/gl/multi images there
set -eu
cd "$(dirname "$0")/.."
IMAGE=$(docker/build-image.sh)

mount=""
if [ -n "${OUT:-}" ]; then
    mkdir -p "$OUT"
    mount="-v $(cd "$OUT" && pwd):/out"
fi

# shellcheck disable=SC2086
docker run --rm $mount -e OUT=${OUT:+/out} "$IMAGE" sh -c '
    set -e
    cd libs/raytrace
    gcc -O2 -Wall -Wextra -DHAVE_CONFIG_H -I../.. -I. -I../math -I../scene \
        tests/gl_multi_check.c -o /tmp/gl_multi_check \
        .libs/libraytrace.a ../scene/.libs/libscene.a ../thread/.libs/libthread.a \
        -lEGL -lGL -lm -lpthread
    EGL_PLATFORM=surfaceless /tmp/gl_multi_check'
