#!/bin/sh
# GPU rtworkers across containers, on Mesa's software OpenGL (llvmpipe).
#
# Two workers: "gpu" offers only its GPU (--threads 0), "both" its GPU and
# two CPU threads (it splits each band it gets between them). The host
# runs rtsplit with "cpu:2,remote:auto": it must find both by broadcast,
# hear what each offers, and get frames that match a local CPU render.
# GPU floating point differs slightly from the CPU's, so the check is
# --tolerance (visible differences only), not bit-exact.
#
#   docker/gpu-worker-test.sh
#   OUT=/some/dir docker/gpu-worker-test.sh
#
# llvmpipe runs on the CPU, so this checks the plumbing (headless context
# in a worker, GL bands over the wire), not GPU speed.
set -eu
cd "$(dirname "$0")/.."

IMAGE=$(docker/build-image.sh)
NET=c-gputest
WORKER=/src/apps/rtworker/rtworker
SPLIT=/src/libs/raytrace/tools/rtsplit
OUT=${OUT:-$(mktemp -d)}
mkdir -p "$OUT"
WORKERS="gpu both"

cleanup() {
    for w in $WORKERS; do docker rm -f "rt-$w" >/dev/null 2>&1 || true; done
    docker rm -f rt-host >/dev/null 2>&1 || true
    docker network rm "$NET" >/dev/null 2>&1 || true
}
trap cleanup EXIT
cleanup
docker network create "$NET" >/dev/null

# --gpu: offer llvmpipe even though it's software (normally skipped).
echo "starting workers: gpu (GPU only), both (GPU + 2 CPU threads)"
docker run -d --name rt-gpu --network "$NET" "$IMAGE" \
    "$WORKER" --name gpu --gpu --threads 0 --no-nice >/dev/null
docker run -d --name rt-both --network "$NET" "$IMAGE" \
    "$WORKER" --name both --gpu --threads 2 --no-nice >/dev/null
# llvmpipe compiles the shader at the first dispatch, which rtworker does
# before listening: a minute or two for the full compute shader. Wait for
# both to say they're up.
for w in $WORKERS; do
    i=0
    until docker logs "rt-$w" 2>&1 | grep -q " on port "; do
        i=$((i + 1))
        [ "$i" -gt 600 ] && { echo "worker $w never came up:"; docker logs "rt-$w"; exit 1; }
        sleep 1
    done
done
echo "  up: $(docker logs rt-gpu 2>&1 | grep "ready in")"

# 400 frames so the run outlasts the workers' 5 s status lines, which the
# last check reads. Trials off on the host: llvmpipe shares this machine's CPU with
# everything else, so the host would rightly leave a worker out, and this
# test is about every worker's bands coming back right.
echo "running the host for 400 frames"
docker run --rm --name rt-host --network "$NET" -e RT_MULTI_PROBE=0 "$IMAGE" \
    "$SPLIT" --spec cpu:2,remote:auto --size 256x144 --frames 400 --every 40 \
             --verify --tolerance 0.5 --gbuffer > "$OUT/host.log" 2>&1 && host_rc=0 || host_rc=$?
for w in $WORKERS; do docker logs "rt-$w" > "$OUT/$w.log" 2>&1 || true; done

# ---- checks ----

HOST="$OUT/host.log"
failures=0
ok()  { echo "  ok    $1"; }
bad() { echo "  FAIL  $1"; failures=$((failures + 1)); }
check() { if eval "$2"; then ok "$1"; else bad "$1"; fi; }

echo "checks:"
header=$(head -n 1 "$HOST")
check "workers opened a GL context: $(grep -h "^GPU:" "$OUT/gpu.log" | head -n 1)" \
      'grep -q "^GPU: llvmpipe" "$OUT/gpu.log" && grep -q "^GPU: llvmpipe" "$OUT/both.log"'
check "host found both and what they offer: $header" \
      'echo "$header" | grep -q "gpu (llvmpipe)" && echo "$header" | grep -q "both (llvmpipe + CPU x2)"'
check "frames match a local CPU render: $(tail -n 1 "$HOST" | sed "s/.*, //")" \
      '[ "$host_rc" -eq 0 ] && grep -q "differ visibly" "$HOST"'
last=$(grep "^frame" "$HOST" | tail -n 1)
check "both workers got rows" \
      'echo "$last" | grep -q "gpu (llvmpipe) [1-9]" && echo "$last" | grep -q "both (llvmpipe + CPU x2) [1-9]"'
check "the GPU+CPU worker split its bands: $(grep -h "serving" "$OUT/both.log" | tail -n 1 | sed "s/.*ms (/(/; s/), rtt.*/)/")" \
      'grep "serving" "$OUT/both.log" | grep -q "(llvmpipe [0-9]*%.* / CPU"'

echo
echo "last frame: $last"
echo "logs in $OUT"
[ "$failures" -eq 0 ] && echo "all checks passed" || { echo "$failures check(s) failed"; exit 1; }
