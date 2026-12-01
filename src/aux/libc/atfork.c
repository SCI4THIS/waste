/* Shared-v1 fork handlers. Handler code leases live for the process lifetime,
 * matching POSIX registration lifetime and preventing dlclose from invalidating
 * a callback still present in the registry. */
#ifdef WASTE_SHARED_MEMORY_V1
#include <pthread.h>
#include <unistd.h>
#include <errno.h>
#include <stdint.h>
#include "include/callback-admission.h"

#define ATFORK_MAX 64
typedef void (*atfork_handler)(void);
typedef struct { atfork_handler prepare, parent, child; } atfork_entry;
static atfork_entry handlers[ATFORK_MAX];
static uint32_t handler_count;
static pthread_mutex_t handlers_mutex = PTHREAD_MUTEX_INITIALIZER;

extern int atfork_retain(uint32_t)
    __attribute__((import_module("waste_kernel"), import_name("callback_retain_v1")));
extern int atfork_release(uint32_t)
    __attribute__((import_module("waste_kernel"), import_name("callback_release_v1")));
extern pid_t atfork_fork(void)
    __attribute__((import_module("env"), import_name("fork")));
extern void __waste_keys_after_fork(void);
extern void __waste_tls_after_fork(void);
extern void __waste_rwlocks_after_fork(void);
extern void __waste_condition_after_fork(void);
extern void __waste_allocator_after_fork(pthread_t);
extern void __waste_stdio_after_fork(pthread_t);
extern void __waste_environment_after_fork(pthread_t);
extern void __waste_identity_after_fork(pthread_t);
extern void __waste_locale_after_fork(pthread_t);
extern void __waste_exit_after_fork(pthread_t);
extern void __waste_mutex_after_fork(pthread_mutex_t *, pthread_t);

static int retain(atfork_handler callback, uint32_t *pin) {
    if (!callback) { *pin = 0; return 0; }
    int result = atfork_retain((uint32_t)(uintptr_t)callback);
    if (result < 0) return -result;
    *pin = (uint32_t)result;
    return 0;
}

int pthread_atfork(void (*prepare)(void), void (*parent)(void),
                   void (*child)(void)) {
    uint32_t pins[3] = {0, 0, 0};
    atfork_handler callbacks[3] = {prepare, parent, child};
    int error = pthread_mutex_lock(&handlers_mutex);
    if (error) return error;
    if (handler_count == ATFORK_MAX) {
        if (pthread_mutex_unlock(&handlers_mutex)) __builtin_trap();
        return EAGAIN;
    }
    for (unsigned i = 0; i < 3; i++) {
        error = retain(callbacks[i], &pins[i]);
        if (error) {
            while (i) { i--; if (pins[i] && atfork_release(pins[i])) __builtin_trap(); }
            if (pthread_mutex_unlock(&handlers_mutex)) __builtin_trap();
            return error == ENOSPC ? EAGAIN : error;
        }
    }
    handlers[handler_count++] = (atfork_entry){prepare, parent, child};
    error = pthread_mutex_unlock(&handlers_mutex);
    if (error) __builtin_trap();
    /* Pins intentionally remain registered until process teardown. */
    return 0;
}

pid_t fork(void) {
    atfork_entry snapshot[ATFORK_MAX];
    int error = pthread_mutex_lock(&handlers_mutex);
    if (error) { errno = error; return -1; }
    uint32_t count = handler_count;
    for (uint32_t i = 0; i < count; i++) snapshot[i] = handlers[i];
    error = pthread_mutex_unlock(&handlers_mutex);
    if (error) __builtin_trap();

    for (uint32_t i = count; i; i--)
        if (snapshot[i - 1].prepare) snapshot[i - 1].prepare();

    /* Freeze the registry across the process snapshot. A registration racing
     * with fork either completes first or waits until the parent/child has
     * repaired and released this private lock. */
    error = pthread_mutex_lock(&handlers_mutex);
    if (error) {
        for (uint32_t i = 0; i < count; i++)
            if (snapshot[i].parent) snapshot[i].parent();
        errno = error;
        return -1;
    }
    int admission = __waste_callback_admission_enter();
    pid_t result = atfork_fork();
    int saved_errno = errno;
    if (result == 0) {
        /* Discard callback leases and lock wait records belonging to vanished
         * threads before application child handlers can use libc or dlclose. */
        pthread_t survivor = pthread_self();
        /* The lock is held by the surviving thread across the snapshot.
         * Repair its vanished waiters before unlocking and calling handlers. */
        __waste_mutex_after_fork(&handlers_mutex, survivor);
        if (pthread_mutex_unlock(&handlers_mutex)) __builtin_trap();
        __waste_allocator_after_fork(survivor);
        __waste_callback_admission_after_fork(survivor);
        __waste_stdio_after_fork(survivor);
        __waste_environment_after_fork(survivor);
        __waste_identity_after_fork(survivor);
        __waste_locale_after_fork(survivor);
        __waste_exit_after_fork(survivor);
        __waste_condition_after_fork();
        __waste_rwlocks_after_fork();
        __waste_keys_after_fork();
        __waste_tls_after_fork();
        __waste_callback_admission_leave(admission);
        for (uint32_t i = 0; i < count; i++)
            if (snapshot[i].child) snapshot[i].child();
    } else {
        __waste_callback_admission_leave(admission);
        if (pthread_mutex_unlock(&handlers_mutex)) __builtin_trap();
        for (uint32_t i = 0; i < count; i++)
            if (snapshot[i].parent) snapshot[i].parent();
        if (result < 0) errno = saved_errno;
    }
    return result;
}
#endif
