# Video script (under 3:00, 1080p, upload to YouTube as Public)

| Time | Show | Say |
|---|---|---|
| 0:00–0:15 | Phone opens the trycloudflare URL, taps **Flood the CPU**. Desktop dashboard: twin goes red, STARVED; safety arm stops smoothly | "This robot arm runs on QNX 8.0, and anyone on the internet can attack it. Watch." |
| 0:15–0:40 | One architecture slide (README diagram) | "Cobots now run AI planners: untrusted code. The motors can't depend on it. Same 1 kHz control loop, twice: one at SCHED_FIFO 60, one at default priority." |
| 0:40–1:10 | Flood again. Point at missed deadlines (safety 0 vs twin thousands) and "unsupervised motion" | "Every core is flooded at priority 30. The safety loop doesn't miss a tick. It sees the planner's heartbeat die and brings the arm to a controlled stop. The twin is starved: its motors coast on the last command, unsupervised." |
| 1:10–1:30 | **Kill the AI planner** → supervisor log "restarted in N µs" | "Kill the AI outright. The supervisor restarts it in microseconds, and the arm holds a safe stop until it's back." |
| 1:30–1:50 | **Poison** → HOLD, gate rejects counter | "Feed it hallucinated joint targets. The deterministic gate rejects them, so the AI never touches the motors." |
| 1:50–2:30 | Terminal: `uname -a`, `pidin -p control` (priorities 60 vs 10), editor at `tick_init()`, `commands()`, `plan_read()` | "Real QNX: a timer pulse into MsgReceivePulse, ClockCycles timing, name_attach and MsgSend for commands, posix_spawn supervision. Setpoints go through a lock-free seqlock, because MsgSend would pass the planner's priority on to the loop." |
| 2:30–2:55 | Dashboard footer + links | "Honest limits: simulated arm, QEMU, relative numbers. Try it yourself at the link below. Code is MIT on GitHub." |

Before recording, run `bin/bmrctl` attacks once to warm up, and restart (`start_qnx.sh`) so the counters start at 0.
