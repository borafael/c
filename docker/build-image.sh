#!/bin/sh
# Build the Linux image (default tag c-linux) from the files git tracks
# plus new, non-ignored files, so in-tree build output from the host
# never reaches the image.
set -eu
cd "$(dirname "$0")/.."
IMAGE=${IMAGE:-c-linux}
git ls-files -co --exclude-standard -z \
    | tar --null -T - -cf - \
    | docker build -q -t "$IMAGE" -f docker/Dockerfile - >/dev/null
echo "$IMAGE"
