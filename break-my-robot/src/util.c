/* util.c - small helpers shared by all binaries. */
#include "bmr.h"
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* Set the calling thread's policy/priority. fifo=0 => default policy. */
int bmr_set_prio(int fifo, int prio)
{
    struct sched_param sp;
    memset(&sp, 0, sizeof sp);
#ifdef __QNX__
    /* On QNX the default user policy is round-robin at priority 10. */
    sp.sched_priority = prio;
    return pthread_setschedparam(pthread_self(), fifo ? SCHED_FIFO : SCHED_RR, &sp);
#else
    if (!fifo) {
        sp.sched_priority = 0;
        return pthread_setschedparam(pthread_self(), SCHED_OTHER, &sp);
    }
    sp.sched_priority = prio;
    return pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
#endif
}

/* Write a file atomically (tmp + rename) so readers never see half a JSON. */
int bmr_write_atomic(const char *path, const char *buf, int len)
{
    char tmp[256];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return -1;
    int w = (int)write(fd, buf, (size_t)len);
    close(fd);
    if (w != len) return -1;
    return rename(tmp, path);
}

void bmr_mkdir(void)
{
    if (mkdir(BMR_DIR, 0755) != 0 && errno != EEXIST)
        perror("mkdir " BMR_DIR);
}
