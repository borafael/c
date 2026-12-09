# Linux build of the monorepo, used to run the test suites on Linux and
# (later) as the image for multi-container network tests.
#
# Don't build this directly from the repo root: the in-tree build output
# would end up in the context. Use docker/linux-check.sh, which sends only
# the files git tracks (plus new, non-ignored ones).
FROM debian:bookworm

# Kept in its own layer so source changes don't reinstall packages.
# iproute2 provides `tc` for netem network shaping; the EGL / Mesa
# packages give a headless software OpenGL 4.5 (llvmpipe) for
# docker/gl-test.sh.
RUN apt-get update \
 && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
      build-essential autoconf automake libtool pkg-config \
      check libsdl2-dev iproute2 iputils-ping \
      libegl-dev libgl-dev libegl-mesa0 libgl1-mesa-dri \
 && rm -rf /var/lib/apt/lists/*

COPY . /src
WORKDIR /src
RUN autoreconf -i \
 && ./configure CFLAGS="-O2 -Wall -Wextra" \
 && make -j"$(nproc)"
