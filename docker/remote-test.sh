#!/bin/sh
# Remote rendering across containers on a virtual LAN.
#
# Three rtworker containers with different links (netem shapes what each
# one sends back, i.e. the rendered pixels), and a host running rtsplit
# with "cpu:2,remote:auto": it must find all three by broadcast, split
# every frame between itself and them, and produce exactly the frames a
# local render does. Partway through, one worker is killed outright; no
# frame may come out wrong, and its rows go to the others. A second host
# trying a worker that's already busy must be told why.
#
#   docker/remote-test.sh
#   OUT=/some/dir docker/remote-test.sh
#
# Timings here say little: all containers share this machine's CPU.
set -eu
cd "$(dirname "$0")/.."

IMAGE=$(docker/build-image.sh)
NET=c-remotetest
WORKER=/src/apps/rtworker/rtworker
SPLIT=/src/libs/raytrace/tools/rtsplit
OUT=${OUT:-$(mktemp -d)}
mkdir -p "$OUT"
WORKERS="near far flaky"
KILL_AT_S=4

cleanup() {
    for w in $WORKERS; do docker rm -f "rt-$w" >/dev/null 2>&1 || true; done
    docker rm -f rt-host rt-host2 >/dev/null 2>&1 || true
    docker network rm "$NET" >/dev/null 2>&1 || true
}
trap cleanup EXIT
cleanup
docker network create "$NET" >/dev/null

# worker NAME "NETEM ARGS"
worker() {
    docker run -d --name "rt-$1" --network "$NET" --cap-add NET_ADMIN \
        -e NETEM="$2" "$IMAGE" sh -c '
            if [ -n "$NETEM" ]; then tc qdisc add dev eth0 root netem $NETEM || exit 1; fi
            exec "$0" "$@"' "$WORKER" --name "$1" --threads 2 --no-nice >/dev/null
}

echo "starting workers: near (2 ms, 300 Mbit/s), far (15 ms, 60 Mbit/s), flaky"
worker near  "delay 2ms 0.5ms rate 300mbit"
worker far   "delay 15ms 4ms rate 60mbit"
worker flaky "delay 2ms"
sleep 1

echo "running the host for 200 frames (killing 'flaky' after ${KILL_AT_S} s)"
( sleep "$KILL_AT_S"; docker kill rt-flaky >/dev/null ) &
# A second host asks 'near' while the first one is using it.
( sleep 2; docker run --rm --name rt-host2 --network "$NET" "$IMAGE" \
      "$SPLIT" --spec remote:rt-near --frames 3 > "$OUT/host2.log" 2>&1 || true ) &
docker run --rm --name rt-host --network "$NET" "$IMAGE" \
    "$SPLIT" --spec cpu:2,remote:auto --size 320x180 --frames 200 --every 10 \
             --verify --gbuffer > "$OUT/host.log" 2>&1 && host_rc=0 || host_rc=$?
wait
for w in $WORKERS; do docker logs "rt-$w" > "$OUT/$w.log" 2>&1 || true; done

# ---- checks ----

HOST="$OUT/host.log"
failures=0
ok()  { echo "  ok    $1"; }
bad() { echo "  FAIL  $1"; failures=$((failures + 1)); }
check() { if eval "$2"; then ok "$1"; else bad "$1"; fi; }

echo "checks:"
header=$(head -n 1 "$HOST")
check "host found all three workers: $header" \
      '[ "$(echo "$header" | grep -o "(CPU x2)" | wc -l)" -eq 3 ]'
check "every frame identical to a local render (pixels and G-buffer)" \
      'grep -q "0 differing pixels in total" "$HOST" && [ "$host_rc" -eq 0 ]'
check "the killed worker was dropped" 'grep -q "flaky (CPU x2) 0% .*(gone)" "$HOST"'
check "frames kept coming after the kill" \
      '[ "$(grep -c "(gone)" "$HOST")" -ge 5 ]'
last=$(grep "^frame" "$HOST" | tail -n 1)
near=$(echo "$last" | sed -n 's/.*near (CPU x2) \([0-9]*\)%.*/\1/p')
far=$(echo "$last" | sed -n 's/.*far (CPU x2) \([0-9]*\)%.*/\1/p')
check "the far worker gets fewer rows than the near one (near $near%, far $far%)" \
      '[ -n "$near" ] && [ -n "$far" ] && [ "$far" -lt "$near" ]'
check "a second host is told the worker is busy" 'grep -q "busy: in use by" "$OUT/host2.log"'
check "workers logged the host" 'grep -q "connected" "$OUT/near.log" && grep -q "left after" "$OUT/near.log"'

echo
echo "last frame: $last"
echo "logs in $OUT"
[ "$failures" -eq 0 ] && echo "all checks passed" || { echo "$failures check(s) failed"; exit 1; }
