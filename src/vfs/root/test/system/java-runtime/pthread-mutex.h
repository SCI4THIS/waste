#ifndef JAVA_PTHREAD_MUTEX_PROBE_H
#define JAVA_PTHREAD_MUTEX_PROBE_H
#include <pthread.h>
#include <stdint.h>
#include <errno.h>
#include <unistd.h>

struct mutex_probe {
    pthread_mutex_t lock, owned;
    unsigned ready, counter, complement;
    unsigned rows[4][8];
};
struct mutex_argument { struct mutex_probe *probe; unsigned index; };

/* Observations only. Each row belongs to one worker; shared data is protected
 * by the tested mutex. Sleeping inside the lock forces real contention. */
static void *mutex_probe_worker(void *pointer) {
    struct mutex_argument *arg = (struct mutex_argument *)pointer;
    struct mutex_probe *probe = arg->probe;
    unsigned *row = probe->rows[arg->index];
    struct timespec deadline, invalid = {0, 1000000000};
    errno = 80 + arg->index;
    row[0] = pthread_mutex_trylock(&probe->lock);
    row[1] = pthread_mutex_unlock(&probe->owned);
    row[2] = pthread_mutex_timedlock(&probe->lock, &invalid);
    clock_gettime(CLOCK_REALTIME, &deadline);
    deadline.tv_nsec += 2000000;
    if (deadline.tv_nsec >= 1000000000) { deadline.tv_sec++; deadline.tv_nsec -= 1000000000; }
    row[3] = pthread_mutex_timedlock(&probe->lock, &deadline);
    __atomic_add_fetch(&probe->ready, 1, __ATOMIC_RELEASE);
    for (unsigned round = 0; round < 8; round++) {
        clock_gettime(CLOCK_REALTIME, &deadline);
        deadline.tv_sec += 10;
        int status = round ? pthread_mutex_lock(&probe->lock) :
            pthread_mutex_timedlock(&probe->lock, &deadline);
        if (status) { row[4] = status; break; }
        unsigned previous = probe->counter;
        if (probe->complement != ~previous) row[5]++;
        usleep(1000);
        if (probe->counter != previous || probe->complement != ~previous) row[5]++;
        probe->counter = previous + 1;
        probe->complement = ~(previous + 1);
        status = pthread_mutex_unlock(&probe->lock);
        if (status) { row[6] = status; break; }
    }
    row[7] = errno;
    return (void *)(uintptr_t)(200 + arg->index);
}
#endif
