/*
 * supervisor.c - starts, watches and restarts every process of the robot.
 *
 *   - posix_spawn()s: planner, control safety, control twin
 *   - reaper thread: waitpid() -> logs cause -> respawns, measures restart time
 *   - command thread: QNX name_attach("bmr_supervisor") + MsgReceive()/MsgReply()
 *     handles visitor chaos: FLOOD (spawn chaos), KILL / FREEZE / POISON planner
 *   - runs at SCHED_FIFO 50 so it can still restart things during a CPU flood
 *   - writes /tmp/bmr/supervisor.json (children + last 30 events) for the UI
 */
#include "bmr.h"
#include <errno.h>
#include <fcntl.h>
#include <libgen.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __QNX__
#include <sys/dispatch.h>
#include <sys/iomsg.h>
#include <sys/neutrino.h>
#else
#include <sys/socket.h>
#include <sys/un.h>
#endif

extern char **environ;

typedef struct { const char *role; const char *bin; const char *arg; pid_t pid; int restarts; } child_t;
static child_t kids[] = {
    { "planner", "planner", NULL,     0, 0 },
    { "safety",  "control", "safety", 0, 0 },
    { "twin",    "control", "twin",   0, 0 },
};
#define NKIDS (int)(sizeof kids / sizeof kids[0])

static char bindir[512];
static pthread_mutex_t mx = PTHREAD_MUTEX_INITIALIZER;
static pid_t chaos_pid = 0;
static uint64_t flood_until = 0;

#define NEV 30
static struct { double t; char text[120]; char kind[12]; } ev[NEV];
static int ev_n = 0, ev_head = 0;

static void event(const char *kind, const char *fmt, ...)
    __attribute__((format(printf, 2, 3)));
#include <stdarg.h>
static void event(const char *kind, const char *fmt, ...)
{
    pthread_mutex_lock(&mx);
    int i = ev_head;
    ev[i].t = bmr_wall_s();
    snprintf(ev[i].kind, sizeof ev[i].kind, "%s", kind);
    va_list ap; va_start(ap, fmt);
    vsnprintf(ev[i].text, sizeof ev[i].text, fmt, ap);
    va_end(ap);
    for (char *c = ev[i].text; *c; c++) if (*c == '"' || *c == '\\') *c = '\'';
    ev_head = (ev_head + 1) % NEV;
    if (ev_n < NEV) ev_n++;
    pthread_mutex_unlock(&mx);
    fprintf(stderr, "[supervisor] %s\n", ev[i].text);
}

static pid_t spawn(const char *bin, const char *arg)
{
    char path[600];
    snprintf(path, sizeof path, "%s/%s", bindir, bin);
    char *argv[] = { (char *)bin, (char *)arg, NULL };
    pid_t pid;
    int rc = posix_spawn(&pid, path, NULL, NULL, argv, environ);
    if (rc != 0) { errno = rc; perror(path); return -1; }
    return pid;
}

/* ------------------------------------------------------------ reaper */
static void *reaper(void *a)
{
    (void)a;
    for (;;) {
        int status;
        pid_t pid = waitpid(-1, &status, 0);
        if (pid == -1) { usleep(100000); continue; }
        uint64_t t_det = bmr_now_ns();

        pthread_mutex_lock(&mx);
        if (pid == chaos_pid) { chaos_pid = 0; pthread_mutex_unlock(&mx);
            event("chaos", "CPU flood ended, hog threads gone"); continue; }
        child_t *k = NULL;
        for (int i = 0; i < NKIDS; i++) if (kids[i].pid == pid) k = &kids[i];
        pthread_mutex_unlock(&mx);
        if (!k) continue;

        char cause[48];
        if (WIFSIGNALED(status)) snprintf(cause, sizeof cause, "killed by signal %d", WTERMSIG(status));
        else snprintf(cause, sizeof cause, "exited with code %d", WEXITSTATUS(status));

        pid_t np = spawn(k->bin, k->arg);
        uint64_t us = (bmr_now_ns() - t_det) / 1000;
        pthread_mutex_lock(&mx);
        k->pid = np > 0 ? np : 0;
        k->restarts++;
        pthread_mutex_unlock(&mx);
        event("restart", "%s (pid %d) %s -> restarted as pid %d in %llu us",
              k->role, (int)pid, cause, (int)np, (unsigned long long)us);
    }
    return NULL;
}

/* ------------------------------------------------------ chaos commands */
static void *thaw(void *a)
{
    intptr_t v = (intptr_t)a;
    pid_t pid = (pid_t)(v & 0xffffffff);
    int secs = (int)(v >> 32);
    sleep((unsigned)secs);
    pthread_mutex_lock(&mx);
    int same = kids[0].pid == pid;
    pthread_mutex_unlock(&mx);
    if (same) { kill(pid, SIGCONT); event("info", "planner pid %d resumed (SIGCONT)", (int)pid); }
    return NULL;
}

static void handle(const bmr_msg_t *m, bmr_reply_t *r)
{
    memset(r, 0, sizeof *r);
    pthread_mutex_lock(&mx);
    pid_t planner = kids[0].pid;
    int flooding = chaos_pid != 0;
    pthread_mutex_unlock(&mx);

    switch (m->cmd) {
    case BMR_CMD_FLOOD: {
        int s = m->arg < 1 ? 1 : m->arg > 10 ? 10 : m->arg;
        if (flooding) { r->status = EBUSY; snprintf(r->text, sizeof r->text, "flood already running"); break; }
        char sa[8]; snprintf(sa, sizeof sa, "%d", s);
        pid_t p = spawn("chaos", sa);
        pthread_mutex_lock(&mx); chaos_pid = p > 0 ? p : 0;
        flood_until = bmr_now_ns() + (uint64_t)s * 1000000000ULL; pthread_mutex_unlock(&mx);
        event("chaos", "visitor flooded every CPU at FIFO %d for %d s", PRIO_HOG, s);
        snprintf(r->text, sizeof r->text, "flooding CPU for %d s", s);
        break; }
    case BMR_CMD_KILL:
        if (planner <= 0 || kill(planner, SIGKILL) != 0) { r->status = ESRCH; snprintf(r->text, sizeof r->text, "no planner"); break; }
        event("chaos", "visitor sent SIGKILL to AI planner pid %d", (int)planner);
        snprintf(r->text, sizeof r->text, "planner %d killed", (int)planner);
        break;
    case BMR_CMD_FREEZE: {
        int s = m->arg < 1 ? 1 : m->arg > 8 ? 8 : m->arg;
        if (planner <= 0 || kill(planner, SIGSTOP) != 0) { r->status = ESRCH; snprintf(r->text, sizeof r->text, "no planner"); break; }
        pthread_t t;
        pthread_create(&t, NULL, thaw, (void *)(((intptr_t)s << 32) | (intptr_t)planner));
        pthread_detach(t);
        event("chaos", "visitor froze AI planner pid %d (SIGSTOP) for %d s", (int)planner, s);
        snprintf(r->text, sizeof r->text, "planner frozen for %d s", s);
        break; }
    case BMR_CMD_POISON:
        if (planner <= 0 || kill(planner, SIGUSR1) != 0) { r->status = ESRCH; snprintf(r->text, sizeof r->text, "no planner"); break; }
        event("chaos", "visitor poisoned the AI planner: out-of-range targets for 2 s");
        snprintf(r->text, sizeof r->text, "planner poisoned");
        break;
    default:
        r->status = EINVAL; snprintf(r->text, sizeof r->text, "unknown command");
    }
}

static void *commands(void *a)
{
    (void)a;
#ifdef __QNX__
    name_attach_t *att = name_attach(NULL, BMR_SUPER_NAME, 0);
    if (!att) { perror("name_attach"); exit(1); }
    union { struct _pulse pulse; uint16_t type; bmr_msg_t m; } msg;
    for (;;) {
        int rcvid = MsgReceive(att->chid, &msg, sizeof msg, NULL);
        if (rcvid == -1) continue;
        if (rcvid == 0) {                                   /* pulse */
            if (msg.pulse.code == _PULSE_CODE_DISCONNECT) ConnectDetach(msg.pulse.scoid);
            continue;
        }
        if (msg.type == _IO_CONNECT) { MsgReply(rcvid, EOK, NULL, 0); continue; }
        if (msg.type > _IO_BASE && msg.type <= _IO_MAX) { MsgError(rcvid, ENOSYS); continue; }
        if (msg.type != BMR_MSG_TYPE) { MsgError(rcvid, EINVAL); continue; }
        bmr_reply_t r;
        handle(&msg.m, &r);
        MsgReply(rcvid, EOK, &r, sizeof r);
    }
#else
    int s = socket(AF_UNIX, SOCK_STREAM, 0);
    struct sockaddr_un addr = { .sun_family = AF_UNIX };
    strncpy(addr.sun_path, BMR_SUPER_SOCK, sizeof addr.sun_path - 1);
    unlink(BMR_SUPER_SOCK);
    if (bind(s, (struct sockaddr *)&addr, sizeof addr) || listen(s, 8)) { perror("bind"); exit(1); }
    for (;;) {
        int c = accept(s, NULL, NULL);
        if (c < 0) continue;
        bmr_msg_t m; bmr_reply_t r;
        if (read(c, &m, sizeof m) == sizeof m && m.type == BMR_MSG_TYPE) {
            handle(&m, &r);
            if (write(c, &r, sizeof r) < 0) { /* client went away */ }
        }
        close(c);
    }
#endif
    return NULL;
}

/* ------------------------------------------------------- state file */
static void write_state(void)
{
    char buf[8192];
    pthread_mutex_lock(&mx);
    uint64_t now = bmr_now_ns();
    double flood_left = (chaos_pid && flood_until > now) ? (flood_until - now) / 1e9 : 0;
    int n = snprintf(buf, sizeof buf, "{\"role\":\"supervisor\",\"pid\":%d,\"t\":%.3f,"
                     "\"flood_left_s\":%.2f,\"children\":{", (int)getpid(), bmr_wall_s(), flood_left);
    for (int i = 0; i < NKIDS; i++)
        n += snprintf(buf + n, sizeof buf - n, "%s\"%s\":{\"pid\":%d,\"restarts\":%d}",
                      i ? "," : "", kids[i].role, (int)kids[i].pid, kids[i].restarts);
    n += snprintf(buf + n, sizeof buf - n, "},\"events\":[");
    for (int i = 0; i < ev_n; i++) {
        int k = (ev_head - 1 - i + NEV) % NEV;        /* newest first */
        n += snprintf(buf + n, sizeof buf - n, "%s{\"t\":%.3f,\"kind\":\"%s\",\"text\":\"%s\"}",
                      i ? "," : "", ev[k].t, ev[k].kind, ev[k].text);
    }
    n += snprintf(buf + n, sizeof buf - n, "]}\n");
    pthread_mutex_unlock(&mx);
    bmr_write_atomic(BMR_DIR "/supervisor.json", buf, n);
}

static void on_term(int sig)
{
    (void)sig;                          /* take the whole robot down with us */
    for (int i = 0; i < NKIDS; i++) if (kids[i].pid > 0) kill(kids[i].pid, SIGKILL);
    if (chaos_pid > 0) kill(chaos_pid, SIGKILL);
    _exit(0);
}

int main(int argc, char **argv)
{
    (void)argc;
    char tmp[512];
    snprintf(tmp, sizeof tmp, "%s", argv[0]);
    snprintf(bindir, sizeof bindir, "%s", getenv("BMR_BIN") ? getenv("BMR_BIN") : dirname(tmp));

    if (bmr_set_prio(1, PRIO_SUPERVISOR) != 0)
        fprintf(stderr, "[supervisor] warning: could not set SCHED_FIFO (run as root)\n");
    signal(SIGPIPE, SIG_IGN);
    signal(SIGTERM, on_term);
    signal(SIGINT, on_term);
    bmr_mkdir();

    /* Fresh, zeroed setpoint segment. */
    shm_unlink(BMR_SHM_PLAN);
    int fd = shm_open(BMR_SHM_PLAN, O_RDWR | O_CREAT, 0666);
    if (fd == -1 || ftruncate(fd, sizeof(bmr_plan_t)) == -1) { perror("shm"); return 1; }
    close(fd);

    for (int i = 0; i < NKIDS; i++) kids[i].pid = spawn(kids[i].bin, kids[i].arg);
    event("info", "supervisor up: planner %d, safety %d, twin %d",
          (int)kids[0].pid, (int)kids[1].pid, (int)kids[2].pid);

    pthread_t t1, t2;
    pthread_create(&t1, NULL, reaper, NULL);
    pthread_create(&t2, NULL, commands, NULL);
    for (;;) { write_state(); usleep(100000); }
}
