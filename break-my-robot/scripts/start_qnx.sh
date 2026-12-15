#!/bin/sh
# Runs ON the QNX target. Starts the supervisor (which starts planner, safety
# loop and twin) and the web server above the CPU-hog priority.
DIR=$(dirname "$0")
cd "$DIR" || exit 1
slay -f supervisor control planner chaos 2>/dev/null
echo "== $(uname -a)"
./bin/supervisor &
sleep 1
pidin -p supervisor -p control -p planner 2>/dev/null | head -20
# 'on -p 40f' = SCHED_FIFO 40: the page stays responsive during a flood,
# while the twin (prio 10) and planner (prio 10) are starved by the hogs (30).
export BMRCTL="$PWD/bin/bmrctl"
exec on -p 40f python3 web/server.py
