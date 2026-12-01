#ifndef JAVA_PTHREAD_SIGNALS_H
#define JAVA_PTHREAD_SIGNALS_H
#include <pthread.h>
#include <signal.h>
#include <semaphore.h>
#include <stdint.h>
#include <unistd.h>
#include <errno.h>
typedef struct signal_probe {
    sem_t ready, go;
    unsigned id, mode, done, rows[27];
    pthread_t tid;
    void *(*entry)(void *);
} signal_probe;
#endif
