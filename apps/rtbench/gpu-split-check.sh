#!/bin/sh
# Why is CPU + GPU slower than the GPU alone? Runs three short tests at
# 1440p on the NVIDIA GPU and prints them one after another:
#
#   1. the splits, with the CPU doing a lot, a little, or nothing
#   2. the GPU alone, CPU idle
#   3. the GPU alone, while another process keeps 16 CPU threads busy
#
# with the GPU's clock and power logged during tests 2 and 3. Run from
# the repo root after building:  apps/rtbench/gpu-split-check.sh
set -u
cd "$(dirname "$0")/../.."
export __NV_PRIME_RENDER_OFFLOAD=1 __GLX_VENDOR_LIBRARY_NAME=nvidia
BENCH=apps/rtbench/rtbench
LOAD=libs/raytrace/tools/rtsplit
[ -x "$BENCH" ] && [ -x "$LOAD" ] || { echo "build first: make -j\$(nproc)"; exit 1; }

gpu_log() {   # gpu_log FILE: log the GPU once a second until killed
    nvidia-smi --query-gpu=clocks.sm,power.draw,temperature.gpu \
               --format=csv,noheader,nounits -l 1 > "$1" 2>/dev/null &
    echo $!
}
summary() {   # summary FILE: average clock and power over the log
    awk -F', ' '{ c += $1; p += $2; n++ }
        END { if (n) printf "   GPU while running: %.0f MHz, %.0f W (%d samples)\n", c/n, p/n, n }' "$1"
}

echo "=== 1. splits"
$BENCH --sizes 2560x1440 --frames 120 --spec opengl --spec cpu:1,opengl --spec cpu:16,opengl \
    | grep -E "GL  |median|ms "

echo
echo "=== 2. GPU alone, CPU idle"
log=$(mktemp); pid=$(gpu_log "$log")
$BENCH --sizes 2560x1440 --frames 1500 --only OpenGL | grep -E "^  OpenGL  "
kill "$pid" 2>/dev/null; summary "$log"

echo
echo "=== 3. GPU alone, 16 CPU threads busy in another process"
$LOAD --spec cpu:16 --size 1920x1080 --frames 1000000 --every 1000000 >/dev/null &
load=$!
sleep 3
log=$(mktemp); pid=$(gpu_log "$log")
$BENCH --sizes 2560x1440 --frames 1500 --only OpenGL | grep -E "^  OpenGL  "
kill "$pid" "$load" 2>/dev/null; summary "$log"
wait 2>/dev/null
echo
echo "done: paste all of this back"
