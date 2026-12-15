/*
 * planner.c - stand-in for a non-critical "AI motion planner".
 *
 * Runs at default priority, publishes pick-and-place setpoints at 50 Hz into
 * shared memory (seqlock) with a heartbeat. It is deliberately untrusted:
 *   SIGUSR1 -> "hallucinates" out-of-range joint targets for 2 seconds.
 * Visitors can also kill it (supervisor restarts it) or freeze it (SIGSTOP),
 * which makes the heartbeat go stale and the safety gate stop the arm.
 */
#include "bmr.h"
#include <fcntl.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

static volatile sig_atomic_t poison_req = 0;
static void on_usr1(int s) { (void)s; poison_req = 1; }

/* Pick-and-place waypoints (shoulder, elbow, wrist), radians. */
static const double WP[][BMR_JOINTS] = {
    {  0.9,  0.6, -0.4 },  /* above bin A   */
    {  0.9,  1.2, -1.0 },  /* pick          */
    {  0.0,  0.3,  0.2 },  /* transit       */
    { -1.0,  1.1, -0.8 },  /* place         */
    { -1.0,  0.5,  0.3 },  /* retreat       */
    {  0.0, -0.4,  0.6 },  /* home          */
};
#define NWP (int)(sizeof WP / sizeof WP[0])

int main(void)
{
    bmr_set_prio(0, PRIO_NORMAL);
    signal(SIGUSR1, on_usr1);
    bmr_mkdir();

    int fd = shm_open(BMR_SHM_PLAN, O_RDWR | O_CREAT, 0666);
    if (fd == -1) { perror("shm_open"); return 1; }
    if (ftruncate(fd, sizeof(bmr_plan_t)) == -1) { /* already sized */ }
    bmr_plan_t *p = mmap(NULL, sizeof *p, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (p == MAP_FAILED) { perror("mmap"); return 1; }

    srand((unsigned)getpid());
    uint64_t t0 = bmr_now_ns(), poison_until = 0, id = 0;
    double seg_s = 1.6;
    char buf[256];
    fprintf(stderr, "[planner] pid %d publishing setpoints at 50 Hz\n", (int)getpid());

    for (;;) {
        uint64_t now = bmr_now_ns();
        if (poison_req) { poison_req = 0; poison_until = now + 2000000000ULL; }
        int poisoned = now < poison_until;

        double t = (now - t0) / 1e9;
        int k = (int)(t / seg_s) % NWP;
        double u = fmod(t, seg_s) / seg_s;
        u = u * u * (3 - 2 * u);                /* smoothstep between waypoints */
        double tgt[BMR_JOINTS];
        for (int j = 0; j < BMR_JOINTS; j++) {
            tgt[j] = WP[k][j] + (WP[(k + 1) % NWP][j] - WP[k][j]) * u;
            if (poisoned) tgt[j] = (j == 1 ? 9.7 : -7.3) + (rand() % 100) / 50.0;
        }

        p->seq++; __sync_synchronize();        /* seqlock write begin */
        p->planner_pid = getpid();
        for (int j = 0; j < BMR_JOINTS; j++) p->target[j] = tgt[j];
        p->plan_id = ++id;
        p->heartbeat_ns = now;
        __sync_synchronize(); p->seq++;        /* seqlock write end   */

        if (id % 5 == 0) {
            int n = snprintf(buf, sizeof buf,
                "{\"role\":\"planner\",\"pid\":%d,\"t\":%.3f,\"plan_id\":%llu,"
                "\"mode\":\"%s\",\"target\":[%.3f,%.3f,%.3f]}\n",
                (int)getpid(), bmr_wall_s(), (unsigned long long)id,
                poisoned ? "HALLUCINATING" : "PLANNING", tgt[0], tgt[1], tgt[2]);
            bmr_write_atomic(BMR_DIR "/planner.json", buf, n);
        }
        usleep(20000);
    }
}
