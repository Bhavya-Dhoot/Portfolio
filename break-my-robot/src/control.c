/*
 * control.c - the 1 kHz robot-arm control loop ("safety_loop").
 *
 * The same binary runs twice:
 *   control safety  -> SCHED_FIFO priority 60  (the QNX safety controller)
 *   control twin    -> default priority 10     (identical code, no RT priority)
 *
 * Each tick it reads the AI planner's setpoint from shared memory and passes
 * it through a deterministic safety gate:
 *   - planner heartbeat older than 100 ms  -> SAFE_STOP (ramp to zero speed)
 *   - setpoint outside joint limits         -> HOLD (reject, keep last good)
 *   - otherwise                             -> RUN  (speed/accel limited)
 *
 * If the loop itself is starved, the motors keep their last velocity: the arm
 * "coasts" unsupervised. That is what happens to the twin under CPU flood.
 *
 * QNX: periodic timer -> SIGEV_PULSE -> MsgReceivePulse(), lateness measured
 *      with ClockCycles().  See tick_init() / tick_wait() / now_ns().
 */
#include "bmr.h"
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#ifdef __QNX__
#include <sys/neutrino.h>
#include <sys/syspage.h>
#define PULSE_TICK (_PULSE_CODE_MINAVAIL + 1)
static int chid = -1;
static uint64_t cycles_per_sec;
static int use_pulse = 0;
#endif
static uint64_t P = BMR_PERIOD_NS;     /* loop period, env BMR_PERIOD_US */

enum { MODE_RUN, MODE_HOLD, MODE_SAFE_STOP };
static const char *MODE_NAME[] = { "RUN", "HOLD", "SAFE_STOP" };

/* State shared between the RT loop and the low-rate JSON writer thread. */
static struct {
    const char *role;
    int      prio, fifo;
    uint64_t ticks, missed, rejections, safe_stops, limit_hits, plan_id;
    double   worst_us, window_us, coast_ms_total, last_coast_ms, hb_age_ms;
    int      mode;
    double   pos[BMR_JOINTS], vel[BMR_JOINTS], target[BMR_JOINTS];
} st;

static volatile int running = 1;
static void on_term(int s) { (void)s; running = 0; }

/* ------------------------------------------------------------------ time */
static uint64_t now_ns(void)
{
#ifdef __QNX__
    uint64_t c = ClockCycles();
    return (c / cycles_per_sec) * 1000000000ULL +
           ((c % cycles_per_sec) * 1000000000ULL) / cycles_per_sec;
#else
    return bmr_now_ns();
#endif
}

/* ------------------------------------------------------------- tick source */
static void tick_init(void)
{
#ifdef __QNX__
    cycles_per_sec = SYSPAGE_ENTRY(qtime)->cycles_per_sec;
    chid = ChannelCreate(0);
    int coid = ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0);
    if (chid == -1 || coid == -1) { perror("channel"); exit(1); }

    /* Pulse priority == our own priority, so the twin doesn't get boosted. */
    struct sigevent ev;
    SIGEV_PULSE_INIT(&ev, coid, st.prio, PULSE_TICK, 0);
    timer_t tid;
    if (timer_create(CLOCK_MONOTONIC, &ev, &tid) == -1) {
        perror("timer_create (falling back to clock_nanosleep)");
        return;
    }
    struct itimerspec its = {
        .it_value    = { 0, (long)P },
        .it_interval = { 0, (long)P },
    };
    if (timer_settime(tid, 0, &its, NULL) == 0) use_pulse = 1;
#endif
}

/* Block until the next tick. next_abs is only used by the POSIX fallback. */
static void tick_wait(uint64_t next_abs_mono)
{
#ifdef __QNX__
    if (use_pulse) {
        struct _pulse p;
        for (;;) {
            if (MsgReceivePulse(chid, &p, sizeof p, NULL) == -1) {
                if (errno == EINTR && !running) return;
                continue;
            }
            if (p.code == PULSE_TICK) return;
        }
    }
    /* fallback: on QNX now_ns() is ClockCycles-based, so sleep relative */
    {
        uint64_t now = now_ns();
        if (next_abs_mono <= now) return;
        uint64_t d = next_abs_mono - now;
        struct timespec rq = { (time_t)(d / 1000000000ULL), (long)(d % 1000000000ULL) };
        nanosleep(&rq, NULL);
        return;
    }
#else
    struct timespec ts = { (time_t)(next_abs_mono / 1000000000ULL),
                           (long)(next_abs_mono % 1000000000ULL) };
    while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL) == EINTR && running) {}
#endif
}

/* ------------------------------------------------------------ planner shm */
static bmr_plan_t *plan;

static void plan_open(void)
{
    int fd = shm_open(BMR_SHM_PLAN, O_RDWR | O_CREAT, 0666);
    if (fd == -1) { perror("shm_open"); exit(1); }
    if (ftruncate(fd, sizeof(bmr_plan_t)) == -1) { /* already sized */ }
    plan = mmap(NULL, sizeof(bmr_plan_t), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (plan == MAP_FAILED) { perror("mmap"); exit(1); }
}

/* Seqlock read: never blocks the RT loop, retries if a write was in progress. */
static int plan_read(bmr_plan_t *out)
{
    for (int i = 0; i < 4; i++) {
        uint32_t s1 = plan->seq;
        __sync_synchronize();
        if (s1 & 1) continue;
        memcpy((void *)out, (const void *)plan, sizeof *out);
        __sync_synchronize();
        if (plan->seq == s1) return 1;
    }
    return 0;
}

/* -------------------------------------------------------------- control */
static void control_step(double dt, uint64_t mono)
{
    static double good[BMR_JOINTS];
    static int have_good = 0;
    bmr_plan_t p;
    int fresh = plan_read(&p);
    double age = fresh ? (double)(mono - p.heartbeat_ns) / 1e6 : 1e9;
    st.hb_age_ms = age;

    int mode;
    if (!fresh || p.planner_pid == 0 || p.heartbeat_ns == 0 ||
        mono - p.heartbeat_ns > (uint64_t)BMR_HEARTBEAT_NS) {
        mode = MODE_SAFE_STOP;
    } else {
        int ok = 1;
        for (int j = 0; j < BMR_JOINTS; j++)
            if (!(p.target[j] >= BMR_JMIN[j] && p.target[j] <= BMR_JMAX[j])) ok = 0;
        if (ok) {
            memcpy(good, (const void *)p.target, sizeof good);
            have_good = 1;
            mode = MODE_RUN;
            st.plan_id = p.plan_id;
        } else {
            if (st.mode != MODE_HOLD) st.rejections++;
            mode = MODE_HOLD;
        }
    }
    if (mode == MODE_SAFE_STOP && st.mode != MODE_SAFE_STOP) st.safe_stops++;
    st.mode = mode;

    const double A = 25.0; /* rad/s^2 */
    for (int j = 0; j < BMR_JOINTS; j++) {
        double want = 0.0;
        if (mode != MODE_SAFE_STOP && have_good) {
            st.target[j] = good[j];
            want = (good[j] - st.pos[j]) / 0.08;
            if (want >  BMR_VMAX) want =  BMR_VMAX;
            if (want < -BMR_VMAX) want = -BMR_VMAX;
        } else {
            st.target[j] = st.pos[j];
        }
        double dv = want - st.vel[j], lim = A * dt;
        if (dv >  lim) dv =  lim;
        if (dv < -lim) dv = -lim;
        st.vel[j] += dv;
        st.pos[j] += st.vel[j] * dt;
    }
}

/* Motors keep their last command while the loop is starved: coast. */
static void coast(double gap_s)
{
    int hit = 0;
    for (int j = 0; j < BMR_JOINTS; j++) {
        st.pos[j] += st.vel[j] * gap_s;
        if (st.pos[j] > BMR_JMAX[j]) { st.pos[j] = BMR_JMAX[j]; st.vel[j] = 0; hit = 1; }
        if (st.pos[j] < BMR_JMIN[j]) { st.pos[j] = BMR_JMIN[j]; st.vel[j] = 0; hit = 1; }
    }
    if (hit) st.limit_hits++;
    st.last_coast_ms = gap_s * 1e3;
    st.coast_ms_total += gap_s * 1e3;
}

/* ------------------------------------------------- JSON writer (20 Hz) */
static void *writer(void *arg)
{
    (void)arg;
    /* One step below the loop: still above the CPU hogs for "safety",
       still starved with the twin (same priority as its loop). */
    if (st.fifo) bmr_set_prio(1, st.prio - 1);
    char path[128], buf[1024];
    snprintf(path, sizeof path, BMR_DIR "/%s.json", st.role);
    while (running) {
        double win = st.window_us; st.window_us = 0;
        int n = snprintf(buf, sizeof buf,
            "{\"role\":\"%s\",\"pid\":%d,\"policy\":\"%s\",\"prio\":%d,"
            "\"t\":%.3f,\"ticks\":%llu,\"missed\":%llu,\"worst_us\":%.1f,"
            "\"window_us\":%.1f,\"mode\":\"%s\",\"rejections\":%llu,"
            "\"safe_stops\":%llu,\"limit_hits\":%llu,\"coast_ms\":%.1f,"
            "\"last_coast_ms\":%.1f,\"hb_age_ms\":%.1f,\"plan_id\":%llu,"
            "\"period_us\":%llu,\"pos\":[%.4f,%.4f,%.4f],\"target\":[%.4f,%.4f,%.4f]}\n",
            st.role, (int)getpid(), st.fifo ? "FIFO" : "default", st.prio,
            bmr_wall_s(), (unsigned long long)st.ticks, (unsigned long long)st.missed,
            st.worst_us, win, MODE_NAME[st.mode], (unsigned long long)st.rejections,
            (unsigned long long)st.safe_stops, (unsigned long long)st.limit_hits,
            st.coast_ms_total, st.last_coast_ms, st.hb_age_ms > 99999 ? 99999 : st.hb_age_ms,
            (unsigned long long)st.plan_id, (unsigned long long)(P / 1000),
            st.pos[0], st.pos[1], st.pos[2], st.target[0], st.target[1], st.target[2]);
        bmr_write_atomic(path, buf, n);
        usleep(50000);
    }
    return NULL;
}

int main(int argc, char **argv)
{
    st.role = (argc > 1) ? argv[1] : "safety";
    st.fifo = strcmp(st.role, "safety") == 0;
    st.prio = st.fifo ? PRIO_SAFETY : PRIO_NORMAL;
    const char *pe = getenv("BMR_PERIOD_US");      /* e.g. 2000 for 500 Hz */
    if (pe && atoi(pe) >= 100 && atoi(pe) <= 100000) P = (uint64_t)atoi(pe) * 1000ULL;
    signal(SIGTERM, on_term);
    signal(SIGINT, on_term);

    if (bmr_set_prio(st.fifo, st.prio) != 0)
        fprintf(stderr, "[%s] warning: could not set priority (run as root)\n", st.role);
    mlockall(MCL_CURRENT | MCL_FUTURE);   /* no page faults in the loop */

    bmr_mkdir();
    plan_open();
    tick_init();

    pthread_t wt;
    pthread_create(&wt, NULL, writer, NULL);

    uint64_t start = now_ns(), last = 0;
    fprintf(stderr, "[%s] pid %d running at %s %d, period %llu us\n",
            st.role, (int)getpid(), st.fifo ? "SCHED_FIFO" : "default", st.prio,
            (unsigned long long)(P / 1000));

    while (running) {
        tick_wait(start + (last + 1) * P);   /* abs time: POSIX fallback only */
        uint64_t now = now_ns();
        uint64_t due = (now - start + P / 2) / P;   /* tick we should be on */
        if (due <= last) continue;                    /* early / queued pulse */

        /* Lateness of the oldest tick we have not serviced yet. */
        int64_t late = (int64_t)(now - (start + (last + 1) * P));
        if (late < 0) late = 0;
        double late_us = late / 1e3;
        /* Stats start after a 1 s warm-up (first-touch page faults, cache
           warm-up). Documented in the README; everything after counts. */
        if (st.ticks * P >= 1000000000ULL) {
            if (late_us > st.worst_us)  st.worst_us = late_us;
            if (late_us > st.window_us) st.window_us = late_us;
            if (due > last + 1) st.missed += due - last - 1;   /* skipped ticks */
        }

        double dt = (double)(due - last) * P / 1e9;
        if (dt > 5.0 * P / 1e9) coast(dt - P / 1e9);                /* starved: coasting */
        control_step(P / 1e9, bmr_now_ns());
        st.ticks++;
        last = due;
    }
    return 0;
}
