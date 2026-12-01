#ifndef JAVA_PTHREAD_EXIT_PROBE_H
#define JAVA_PTHREAD_EXIT_PROBE_H
#include <pthread.h>
#include <stdlib.h>
#include <stdint.h>
#include <errno.h>
#include <unistd.h>

#ifdef __cplusplus
extern "C" {
#endif
int __cxa_atexit(void (*)(void *), void *, void *);
void __cxa_finalize(void *);
#ifdef __cplusplus
}
#endif

struct exit_probe;
struct exit_argument { struct exit_probe *probe; unsigned tag; };
struct exit_probe {
    unsigned ready, start, finalized, failures, completed, nested_status, global_destroyed;
    unsigned seen[66], rows[4][4], callback_depth, overlaps;
    uint64_t active_owner;
    int token_a, token_b;
    struct exit_argument args[66];
};
static void exit_probe_callback(void *);
static void *exit_probe_registrar(void *pointer) {
    struct exit_probe *probe = (struct exit_probe *)pointer;
    if (__cxa_atexit(exit_probe_callback, probe->args + 65, &probe->token_a))
        __atomic_add_fetch(&probe->failures, 1, __ATOMIC_RELAXED);
    return (void *)(uintptr_t)444;
}
static void exit_probe_callback(void *pointer) {
    struct exit_argument *arg = (struct exit_argument *)pointer;
    struct exit_probe *probe = arg->probe;
    uint64_t self = pthread_self(), expected = 0;
    if (!__atomic_compare_exchange_n(&probe->active_owner, &expected, self, 0,
            __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST) && expected != self)
        __atomic_add_fetch(&probe->overlaps, 1, __ATOMIC_RELAXED);
    __atomic_add_fetch(&probe->callback_depth, 1, __ATOMIC_SEQ_CST);
    __atomic_add_fetch(probe->seen + arg->tag, 1, __ATOMIC_RELAXED);
    if (!arg->tag) {
        int status = __cxa_atexit(exit_probe_callback, probe->args + 64, &probe->token_a);
        __atomic_store_n(&probe->nested_status, status, __ATOMIC_RELEASE);
        pthread_t registrar;
        void *result = NULL;
        if (pthread_create(&registrar, NULL, exit_probe_registrar, probe))
            __atomic_add_fetch(&probe->failures, 1, __ATOMIC_RELAXED);
        else if (pthread_join(registrar, &result) || (uintptr_t)result != 444)
            __atomic_add_fetch(&probe->failures, 1, __ATOMIC_RELAXED);
        __cxa_finalize(&probe->token_a);
    }
    void *memory = malloc(128);
    if (!memory) __atomic_add_fetch(&probe->failures, 1, __ATOMIC_RELAXED);
    usleep(1000);
    free(memory);
    if (!__atomic_sub_fetch(&probe->callback_depth, 1, __ATOMIC_SEQ_CST))
        __atomic_store_n(&probe->active_owner, 0, __ATOMIC_SEQ_CST);
    __atomic_add_fetch(&probe->completed, 1, __ATOMIC_RELEASE);
}
static void *exit_probe_worker(void *pointer) {
    struct exit_argument *argument = (struct exit_argument *)pointer;
    struct exit_probe *probe = argument->probe;
    unsigned index = argument->tag / 16, *row = probe->rows[index];
    errno = 80 + index;
    for (unsigned i = 0; i < 16; i++) {
        unsigned tag = index * 16 + i;
        int status = __cxa_atexit(exit_probe_callback, probe->args + tag,
            tag & 1 ? (void *)&probe->token_b : (void *)&probe->token_a);
        if (status) __atomic_add_fetch(&probe->failures, 1, __ATOMIC_RELAXED);
        row[0]++;
        usleep(1000);
    }
    __atomic_add_fetch(&probe->ready, 1, __ATOMIC_RELEASE);
    while (!__atomic_load_n(&probe->start, __ATOMIC_ACQUIRE)) usleep(1000);
    __cxa_finalize(index & 1 ? (void *)&probe->token_b : (void *)&probe->token_a);
    row[1] = 1; row[2] = errno;
    __atomic_add_fetch(&probe->finalized, 1, __ATOMIC_RELEASE);
    return (void *)(uintptr_t)(900 + index);
}
#endif
