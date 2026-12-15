# Break My Robot 🤖🔥

**Attack a QNX 8.0 robot-arm safety controller from your phone.** Flood its CPU, kill its AI planner, freeze it, feed it garbage. The 1 kHz safety loop has to hold its deadline and keep the arm safe. Its *twin* runs the identical binary at default priority, and it doesn't.

- **Category:** Robotics & Medical (robotics framing) · QNX Global Hackathon 2026
- **Target:** QNX SDP 8.0 · QEMU x86_64 (`mkqnximage`). Also builds for aarch64le (Raspberry Pi 5)
- **Toolchain:** `qcc -Vgcc_ntox86_64` (GCC 12, SDP 8.0) · Python 3 from the QNX quick-start image
- **Licence:** MIT

## Why a real-time OS

Collaborative robots are starting to run AI planners: large, fast-changing and untrusted code. The motors must never depend on that code behaving. Break My Robot shows three things a microkernel RTOS gives you:

1. **Deterministic scheduling.** The safety loop runs at `SCHED_FIFO 60`. A CPU flood at priority 30 can't delay it. The same code at priority 10 is starved, and its arm coasts on its last command, unsupervised.
2. **Isolation + restart.** The AI planner is a separate process. Kill it and the `supervisor` restarts it in microseconds while the arm holds a safe stop.
3. **A deterministic gate in front of the AI.** Every 1 ms, the planner's setpoint is checked:
   - stale heartbeat (>100 ms) → `SAFE_STOP` (controlled deceleration)
   - setpoint outside joint limits → `HOLD` (rejected, last good target kept)

## Architecture

```
            visitor's phone / browser
                       │  HTTPS (Cloudflare Quick Tunnel, temporary)
┌──────────────────────┼──────────────── QNX 8.0 (QEMU on my PC) ──────────────┐
│  web/server.py  (FIFO 40)  GET /api/state · POST /api/chaos (whitelist, rate- │
│        │ reads /tmp/bmr/*.json          │ exec bmrctl <action>      limited)  │
│        │                                ▼                                     │
│        │                     bmrctl ──MsgSend──► supervisor (FIFO 50)         │
│        │                                         name_attach("bmr_supervisor")│
│        │                      posix_spawn/waitpid/restart │ SIGKILL/STOP/USR1 │
│        │             ┌───────────────┬──────────────┼───────────┐             │
│        │             ▼               ▼              ▼           ▼             │
│        │      control safety   control twin      planner      chaos           │
│        └──── FIFO 60, 1 kHz    prio 10, 1 kHz    prio 10      FIFO 30 × ncpu  │
│              timer→pulse       (same binary)     "AI", 50 Hz  (5 s flood)     │
│              ▲ seqlock shared memory /bmr_plan ◄──┘                           │
└──────────────────────────────────────────────────────────────────────────────┘
```

## Where the QNX is (for judges)

| File | Function | QNX technology |
|---|---|---|
| `src/control.c` | `tick_init()` | `ChannelCreate`, `ConnectAttach(_NTO_SIDE_CHANNEL)`, `SIGEV_PULSE_INIT` + `timer_create` 1 ms periodic **pulse**. Pulse priority = the loop's own priority, so the twin is never boosted |
| `src/control.c` | `tick_wait()` | `MsgReceivePulse()` blocks the loop until the next tick |
| `src/control.c` | `now_ns()` | `ClockCycles()` + `SYSPAGE_ENTRY(qtime)->cycles_per_sec` lateness timing |
| `src/control.c` | `main()` | lateness, deadline-miss counting, `mlockall`, `control_step()` safety gate, `coast()` starvation model |
| `src/util.c` | `bmr_set_prio()` | `pthread_setschedparam` SCHED_FIFO / SCHED_RR priorities |
| `src/supervisor.c` | `commands()` | **message passing**: `name_attach`, `MsgReceive`, `_IO_CONNECT` handling, `_PULSE_CODE_DISCONNECT`, `MsgReply` |
| `src/supervisor.c` | `reaper()`, `spawn()` | `posix_spawn` + `waitpid` restart, restart latency measured |
| `src/bmrctl.c` | `main()` | `name_open` + `MsgSend` client |
| `src/chaos.c` | `hog()` | one SCHED_FIFO 30 thread per CPU |
| `src/planner.c` | `main()` | POSIX shared memory (`shm_open`) seqlock publisher. The control loop never blocks on the AI |
| `scripts/start_qnx.sh` | | `slay`, `pidin`, `on -p 40f` |

Everything QNX-specific is behind `#ifdef __QNX__`. The `#else` branches are a Linux fallback I use for UI work and CI only.

## Build and run on QNX 8.0 (QEMU)

Prerequisites: QNX Software Center with SDP 8.0 + `com.qnx.qnx800.quickstart.qemu`, and a free QNX Everywhere licence.

```sh
# 1. Boot the QNX 8.0 QEMU target (once)
mkdir ~/qnxvm && cd ~/qnxvm
source ~/qnx800/qnxsdp-env.sh
mkqnximage --type=qemu --run          # leave running; give it >= 2 vCPUs if you can
mkqnximage --getip                    # -> e.g. 172.31.1.11

# 2. Build with qcc and deploy (from this repo)
source ~/qnx800/qnxsdp-env.sh
./scripts/deploy_qnx.sh 172.31.1.11            # make qnx + scp to /tmp/break-my-robot

# 3. Start it on the target
ssh root@172.31.1.11 sh /tmp/break-my-robot/start_qnx.sh

# 4. Open the dashboard
open http://172.31.1.11:8080

# 5. (optional) make it public, temporarily
./scripts/tunnel.sh 172.31.1.11                 # prints https://<random>.trycloudflare.com
```

Raspberry Pi 5: `./scripts/deploy_qnx.sh <pi-ip> aarch64le`.

Manual attacks from the target shell: `bin/bmrctl flood 5 | kill | freeze 3 | poison`.

Tuning: `BMR_PERIOD_US=2000` before starting = 500 Hz loop. Use it if your QEMU host is very noisy. The UI label follows it.

### Record the always-on replay (GitHub Pages)

```sh
python3 tools/record.py http://172.31.1.11:8080 55 docs/replay.json --script   # fires a fixed attack sequence
cp web/index.html docs/index.html
git add docs && git commit -m "QNX replay" && git push
# repo Settings → Pages → Deploy from branch → /docs
```

The page tries the live API first (same origin, or `?api=https://<tunnel>`). If that's offline, it plays `replay.json`. `?replay` forces replay mode. The footer shows which platform recorded it.

> ⚠️ The `docs/replay.json` committed now was recorded on a **Linux dev host**, not QNX: the safety loop there misses deadlines because of VM noise and Linux RT throttling. **Re-record it on QNX before submitting.**

## Linux dev build (no QNX)

```sh
sudo ./scripts/run_host.sh        # make host, supervisor at FIFO 50, web at FIFO 40 → http://localhost:8080
```

## Safety of the public endpoint

- Only 4 whitelisted actions. No user input reaches argv or a shell.
- Per-visitor cooldown (3 s, keyed on `CF-Connecting-IP`) and a per-action global cooldown (flood: 9 s).
- Floods are capped at 10 s and self-terminate. The supervisor restarts anything that dies.
- The tunnel is temporary (`Ctrl-C` kills the URL). The always-on link is a static replay that doesn't run QNX.

## Honest limits

- The arm is simulated (3-joint kinematics, speed/accel limits). There's no hardware.
- It runs on QEMU's virtual CPU. Numbers show **relative** behaviour (safety vs twin) in this demo. They aren't a QNX benchmark.
- Stats start after a 1 s warm-up (first-touch page faults). Every tick after that counts.
- The "AI planner" is a stand-in trajectory generator. The point is that *whatever* model you put there is untrusted and killable.
- The QNX code paths were written against the SDP 8.0 API docs and compile-checked against stub headers. Verify with `make qnx` on your machine.

## Licence

MIT. See `LICENSE`. QNX is a trademark of BlackBerry Ltd. This project isn't affiliated with or endorsed by BlackBerry/QNX.
