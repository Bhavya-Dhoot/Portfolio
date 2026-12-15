# Devpost submission text (copy/paste)

**Title:** Break My Robot: attack a QNX 8.0 robot-arm safety controller from your phone

**Tagline:** Crash its AI, flood its CPU, kill its planner. The safety loop keeps its 1 ms deadline. Its default-priority twin doesn't.

**Category:** Robotics & Medical · also entering: Best Use of QNX-specific Technologies

## Inspiration
Cobots are getting AI planners: big, fast-moving, untrusted code. If the planner crashes, hangs or hallucinates, or the CPU gets swamped, the arm must still stop safely. That's a "cannot-fail" job, and it's what an RTOS microkernel is for.

## What it does
Two copies of the same 1 kHz control loop drive two simulated robot arms on QNX 8.0:
- `control safety` runs at SCHED_FIFO 60.
- `control twin` runs at default priority 10.

Anyone with the link can attack:
- **Flood the CPU:** one FIFO-30 busy thread per core for 5 s.
- **Kill the AI planner:** SIGKILL. The supervisor restarts it, and the measured restart latency appears in the live log.
- **Freeze the planner:** SIGSTOP 3 s. Its heartbeat dies and the gate commands `SAFE_STOP`.
- **Poison the planner:** out-of-range joint targets. The gate rejects them and goes to `HOLD`.

Under a flood, the safety arm makes a controlled stop. The twin's loop is starved, so its arm coasts on its last motor command, unsupervised, and the dashboard shows that in red.

## How we built it (QNX pointers)
- `src/control.c` `tick_init()`/`tick_wait()`: `timer_create` → `SIGEV_PULSE` → `MsgReceivePulse()` 1 kHz loop. Pulse priority equals the loop priority.
- `src/control.c` `now_ns()`: `ClockCycles()` lateness timing. `main()`: deadline-miss accounting. `control_step()`: deterministic safety gate.
- `src/supervisor.c` `commands()`: `name_attach` / `MsgReceive` / `MsgReply` command server. `reaper()`: `posix_spawn` + `waitpid` restart with measured latency.
- `src/bmrctl.c`: `name_open` + `MsgSend` client.
- `src/planner.c`: lock-free seqlock in POSIX shared memory, so the RT loop never blocks on the AI.
- `src/chaos.c`: SCHED_FIFO CPU hogs. `scripts/start_qnx.sh`: `on -p 40f`, `pidin`, `slay`.
- `web/server.py` (stdlib) runs on QNX at FIFO 40. A single-file dashboard and a Cloudflare Quick Tunnel make it public.

## Challenges
- **Priority inheritance.** QNX message passing boosts or drops the receiver to the sender's priority. Feeding setpoints into the loop by `MsgSend` would have dragged the safety loop down to the planner's priority 10. Setpoints go through a seqlock in shared memory instead, and message passing is used for the command plane.
- **Pulse priority.** A timer pulse carries a priority. If the twin's pulse had priority 60, the demo would be meaningless.
- **Making a starved loop *visible*.** We model motor coasting while the loop doesn't run.

## Accomplishments
- One coherent product: controller, supervisor, chaos tooling, live web UI and a replay page.
- Anyone can try it from a phone.

## What we learned
Determinism is a property of the whole system: priorities, pulses, IPC direction, memory locking. It isn't one API call.

## What's next
- Real servos on a Raspberry Pi 5 (`/dev/gpio` PWM).
- Run the planner in a QNX Hypervisor guest.
- Adaptive partitioning to cap the planner's CPU budget.

## Honest limits
- The arm is simulated on QEMU, so the numbers are relative demo behaviour, not a QNX benchmark.
- Stats start after a 1 s warm-up.

**Links:** repo (https://github.com/Bhavya-Dhoot/break-my-robot) · replay (https://bhavya-dhoot.github.io/break-my-robot/) · live replay (GitHub Pages) · current live tunnel URL (posted in the repo README when online) · video
