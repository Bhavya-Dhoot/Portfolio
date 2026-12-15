/*
 * bmr.h - shared definitions for Break My Robot.
 *
 * The production target is QNX SDP 8.0 (x86_64 QEMU or aarch64 RPi5).
 * Everything QNX-specific is under #ifdef __QNX__; the #else branches are a
 * POSIX/Linux fallback used only for host-side development and CI.
 */
#ifndef BMR_H
#define BMR_H

#include <stdint.h>
#include <time.h>

#ifdef __QNX__
#define BMR_DIR        "/tmp/bmr"          /* state files for the web UI   */
#else
#define BMR_DIR        "/dev/shm/bmr"      /* RAM-backed on Linux hosts    */
#endif
#define BMR_SHM_PLAN   "/bmr_plan"         /* planner -> loops setpoints   */
#define BMR_SUPER_NAME "bmr_supervisor"    /* QNX name_attach() name       */
#define BMR_SUPER_SOCK BMR_DIR "/super.sock" /* POSIX fallback socket      */

#define BMR_JOINTS        3
#define BMR_PERIOD_NS     1000000LL       /* 1 kHz control loop           */
#define BMR_HEARTBEAT_NS  100000000LL     /* planner silent > 100 ms => stop */

/* Priorities (QNX: 1..255, default user prio 10). */
#define PRIO_SAFETY     60
#define PRIO_SUPERVISOR 50
#define PRIO_HOG        30
#define PRIO_NORMAL     10

/* Joint limits (radians) and speed limit (rad/s) enforced by the gate. */
static const double BMR_JMIN[BMR_JOINTS] = { -2.6, -2.2, -2.0 };
static const double BMR_JMAX[BMR_JOINTS] = {  2.6,  2.2,  2.0 };
#define BMR_VMAX 2.5

/* ---- planner -> control loop shared memory (seqlock, lock-free) ---- */
typedef struct {
    volatile uint32_t seq;          /* odd while writing                  */
    volatile int32_t  planner_pid;
    volatile uint64_t heartbeat_ns; /* monotonic time of last publish     */
    volatile uint64_t plan_id;
    volatile double   target[BMR_JOINTS];
} bmr_plan_t;

/* ---- supervisor command protocol ---- */
enum { BMR_CMD_FLOOD = 1, BMR_CMD_KILL, BMR_CMD_FREEZE, BMR_CMD_POISON };

typedef struct {
    uint16_t type;      /* BMR_MSG_TYPE (above _IO_MAX on QNX)  */
    uint16_t cmd;
    int32_t  arg;       /* seconds for flood / freeze           */
} bmr_msg_t;

typedef struct {
    int32_t status;     /* 0 = ok, else errno                   */
    char    text[120];
} bmr_reply_t;

#define BMR_MSG_TYPE 0x4242

static inline uint64_t bmr_now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static inline double bmr_wall_s(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (double)ts.tv_sec + ts.tv_nsec / 1e9;
}

int  bmr_set_prio(int fifo, int prio);       /* util.c */
int  bmr_write_atomic(const char *path, const char *buf, int len);
void bmr_mkdir(void);

#endif
