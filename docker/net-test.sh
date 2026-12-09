#!/bin/sh
# Multi-container test of libs/net on a virtual LAN.
#
# Starts several worker containers on one Docker bridge network (each its
# own machine as far as networking goes), shapes some of their links with
# netem, then runs a host that has to find them all by UDP broadcast,
# handshake, and measure them. Partway through, one worker is frozen
# (docker pause) to check it gets noticed as gone.
#
#   docker/net-test.sh            # logs go to a temp dir, printed at the end
#   OUT=/some/dir docker/net-test.sh
#
# Needs Docker; workers run with NET_ADMIN so `tc` can shape their link.
set -eu
cd "$(dirname "$0")/.."

IMAGE=$(docker/build-image.sh)
NET=c-nettest
PROBE=/src/libs/net/tools/netprobe
OUT=${OUT:-$(mktemp -d)}
mkdir -p "$OUT"
WORKERS="fast slow thin old busy"
PAUSE_AT_S=4

cleanup() {
    for w in $WORKERS; do docker rm -f "nt-$w" >/dev/null 2>&1 || true; done
    docker rm -f nt-host >/dev/null 2>&1 || true
    docker network rm "$NET" >/dev/null 2>&1 || true
}
trap cleanup EXIT
cleanup
docker network create "$NET" >/dev/null

# worker NAME "NETEM ARGS" [netprobe args...]
worker() {
    name=$1 netem=$2
    shift 2
    docker run -d --name "nt-$name" --network "$NET" --cap-add NET_ADMIN \
        -e NETEM="$netem" "$IMAGE" sh -c '
            if [ -n "$NETEM" ]; then tc qdisc add dev eth0 root netem $NETEM || exit 1; fi
            exec "$0" worker "$@"' "$PROBE" --name "$name" "$@" >/dev/null
}

echo "starting workers: $WORKERS"
worker fast ""
worker slow "delay 40ms 5ms"
worker thin "rate 20mbit"
worker old  "" --version 2
worker busy "" --reject "busy: hosting"
sleep 1

echo "running host for 10 s (freezing 'fast' after ${PAUSE_AT_S} s)"
( sleep "$PAUSE_AT_S"; docker pause nt-fast >/dev/null ) &
docker run --rm --name nt-host --network "$NET" "$IMAGE" \
    "$PROBE" host --name host --duration 10000 --probe 4000000 > "$OUT/host.log"
wait
docker unpause nt-fast >/dev/null 2>&1 || true
for w in $WORKERS; do docker logs "nt-$w" > "$OUT/$w.log" 2>&1; done

# ---- checks ----

HOST="$OUT/host.log"
failures=0
ok()   { echo "  ok    $1"; }
bad()  { echo "  FAIL  $1"; failures=$((failures + 1)); }

# value EVENT NAME KEY: the KEY=... field of the first EVENT line for NAME.
value() {
    awk -v ev="$1" -v nm="name=$2" -v key="$3=" '
        $1 == ev && $2 == nm {
            for (i = 3; i <= NF; i++)
                if (index($i, key) == 1) { print substr($i, length(key) + 1); exit }
        }' "$HOST"
}

# in_range DESCRIPTION VALUE LO HI
in_range() {
    if [ -n "$2" ] && awk -v v="$2" -v lo="$3" -v hi="$4" 'BEGIN { exit !(v >= lo && v <= hi) }'; then
        ok "$1 ($2)"
    else
        bad "$1 (got '${2:-nothing}', want $3..$4)"
    fi
}

# has DESCRIPTION EVENT NAME TEXT: an EVENT line for NAME containing TEXT.
has() {
    if awk -v ev="$2" -v nm="name=$3" -v txt="$4" '
            $1 == ev && $2 == nm && index($0, txt) { found = 1 }
            END { exit !found }' "$HOST"; then
        ok "$1"
    else
        bad "$1"
    fi
}

echo "checks:"
for w in $WORKERS; do
    in_range "found $w within 2 s (ms)" "$(value found "$w" t)" 0 2000
done
has "fast handshake completed" ready fast ""
in_range "fast: RTT on a clean link (ms)"  "$(value rtt fast rtt_ms)" 0 5
in_range "slow: RTT with 40 ms added (ms)" "$(value rtt slow rtt_ms)" 35 60
in_range "slow: jitter with 5 ms variation (ms)" "$(value rtt slow jitter_ms)" 0.5 15
in_range "thin: worker->host capped at 20 Mbit (Mbit/s)" "$(value bandwidth thin in_mbit)" 12 22
in_range "thin: host->worker not capped (Mbit/s)" "$(value bandwidth thin out_mbit)" 100 1000000
in_range "fast: bandwidth unshaped (Mbit/s)" "$(value bandwidth fast in_mbit)" 100 1000000
has "old: refused for version mismatch" closed old "version mismatch (ours 1, theirs 2)"
has "busy: refused with the worker's reason" closed busy "rejected: busy: hosting"
pause_ms=$((PAUSE_AT_S * 1000))
in_range "fast frozen: connection timed out (ms)" "$(value closed fast t)" "$pause_ms" $((pause_ms + 4500))
has "fast frozen: timeout reason" closed fast "no response"
in_range "fast frozen: dropped from discovery (ms)" "$(value lost fast t)" "$pause_ms" $((pause_ms + 5000))

echo "logs: $OUT"
if [ "$failures" -ne 0 ]; then
    echo "$failures check(s) failed"
    exit 1
fi
echo "all checks passed"
