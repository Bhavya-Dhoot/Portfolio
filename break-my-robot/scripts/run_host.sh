#!/bin/sh
# Linux dev run (no QNX). Needs root for SCHED_FIFO. Ctrl-C stops everything.
set -e
cd "$(dirname "$0")/.."
make -s host
mkdir -p bin && cp build/host/* bin/
trap 'kill 0' INT TERM EXIT
chrt -f 50 ./bin/supervisor &
sleep 1
BMR_PLATFORM="Linux host (dev build, not QNX)" chrt -f 40 python3 web/server.py
