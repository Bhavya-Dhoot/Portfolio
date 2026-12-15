/*
 * chaos.c - CPU flood. Spawned by the supervisor when a visitor presses
 * "Flood CPU". Starts one busy thread per CPU at SCHED_FIFO priority 30:
 * above everything at the default priority (twin, planner), below the
 * safety loop (60) and the supervisor (50). Exits by itself.
 *
 * usage: chaos <seconds>
 */
#include "bmr.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

static uint64_t deadline;

static void *hog(void *arg)
{
    (void)arg;
    bmr_set_prio(1, PRIO_HOG);
    volatile uint64_t x = 0;
    while (bmr_now_ns() < deadline)
        for (int i = 0; i < 20000; i++) x += i;
    return NULL;
}

int main(int argc, char **argv)
{
    int secs = argc > 1 ? atoi(argv[1]) : 5;
    if (secs < 1) secs = 1;
    if (secs > 10) secs = 10;
    long n = sysconf(_SC_NPROCESSORS_ONLN);
    if (n < 1) n = 1;
    if (n > 64) n = 64;

    bmr_set_prio(1, PRIO_HOG + 1);   /* so we can create all threads */
    deadline = bmr_now_ns() + (uint64_t)secs * 1000000000ULL;
    fprintf(stderr, "[chaos] %ld hog threads at FIFO %d for %d s\n", n, PRIO_HOG, secs);

    pthread_t th[64];
    for (long i = 0; i < n; i++) pthread_create(&th[i], NULL, hog, NULL);
    for (long i = 0; i < n; i++) pthread_join(th[i], NULL);
    return 0;
}
