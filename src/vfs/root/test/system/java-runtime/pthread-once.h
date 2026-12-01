#ifndef JAVA_ONCE_PROBE_H
#define JAVA_ONCE_PROBE_H
#include <pthread.h>
#include <semaphore.h>
#include <errno.h>
#include <stdint.h>
#include <unistd.h>
typedef struct {
    pthread_once_t control;
    void (*initialize)(void);
    sem_t ready, release;
    unsigned calls, first, second, third;
    unsigned returns[4], errors[4], attempts;
} once_probe;
typedef struct { once_probe *probe; unsigned id; } once_argument;
static void *once_worker(void *pointer) {
    once_argument *argument = (once_argument *)pointer;
    once_probe *probe = argument->probe;
    unsigned id = argument->id;
    errno = 80 + id;
    if (sem_post(&probe->ready)) return (void *)99;
    probe->returns[id] = pthread_once(&probe->control, probe->initialize);
    probe->errors[id] = errno;
    return (void *)(uintptr_t)(probe->first == 17 && probe->second == 34 && probe->third == 51);
}
#endif
