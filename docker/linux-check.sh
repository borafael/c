#!/bin/sh
# Build the repo in a Debian container and run `make check` there.
#
#   docker/linux-check.sh                 # every test suite
#   docker/linux-check.sh -C libs/net     # extra args go to `make check`
set -eu
IMAGE=$("$(dirname "$0")/build-image.sh")
docker run --rm "$IMAGE" make check "$@"
