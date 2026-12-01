/* POSIX cleanup and compiler C++ TLS termination. Nodes live in process data, never in borrowed
 * peer stacks/TLS. Only indices and drain state belong to compiler TLS. */
#ifdef WASTE_SHARED_MEMORY_V1
#include <pthread.h>
#include <stdlib.h>
#include <unistd.h>
#include <waste/wait.h>
#include "include/mutation.h"
#include "include/callback-admission.h"

extern int tls_retain_callback(uint32_t, uint32_t)
    __attribute__((import_module("waste_kernel"), import_name("callback_retain_dso_v1")));
extern int tls_release_callback(uint32_t)
    __attribute__((import_module("waste_kernel"), import_name("callback_release_v1")));
extern int tls_bind_finalizer(uint32_t)
    __attribute__((import_module("waste_kernel"), import_name("thread_set_finalizer_v2")));
extern void __waste_keys_finalize(void);
extern void __waste_exit_thread_finalize(void) __attribute__((visibility("hidden")));

#define FINALIZER_RECORD_MAX 1024
typedef struct {
    pthread_t owner;
    void (*destructor)(void *);
    void *argument;
    uint32_t pin, next, token, extra_pin;
} termination_record;
_Static_assert(sizeof(termination_record) == 32, "wasm32 termination record layout");
_Static_assert(sizeof(__waste_cleanup_frame) == 4, "wasm32 cleanup frame ABI");
_Static_assert(FINALIZER_RECORD_MAX == 1024, "cleanup tokens reserve ten index bits");
static termination_record records[FINALIZER_RECORD_MAX];
static uint32_t registry_lock, registry_pid, cleanup_serial;
static _Thread_local uint32_t tls_head, cleanup_head, running_cleanup;
static _Thread_local int draining;

static void discard(termination_record *record) {
    if (record->pin && tls_release_callback(record->pin)) __builtin_trap();
    if (record->extra_pin && tls_release_callback(record->extra_pin)) __builtin_trap();
    *record = (termination_record){0};
}

static void registry_enter(void) {
    for (;;) {
        if (waste_kernel_mutation_enter_v1()) __builtin_trap();
        unsigned expected = 0;
        if (__atomic_compare_exchange_n(&registry_lock, &expected, 1, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) break;
        if (waste_kernel_mutation_leave_v1()) __builtin_trap();
        if (expected != 1) __builtin_trap();
        int status = waste_wait_word(&registry_lock, 1, WASTE_WAIT_CLOCK_NONE, 0);
        if (status && status != -EAGAIN && status != -EINTR) __builtin_trap();
    }
    uint32_t pid = (uint32_t)getpid();
    if (__atomic_load_n(&registry_pid, __ATOMIC_RELAXED) != pid) {
        pthread_t survivor = pthread_self();
        /* A running callback keeps its node and lease through fork. Pending
         * and running peer nodes disappear without invoking their arguments. */
        for (unsigned i = 0; i < FINALIZER_RECORD_MAX; i++)
            if (records[i].owner && records[i].owner != survivor) discard(&records[i]);
        __atomic_store_n(&registry_pid, pid, __ATOMIC_RELEASE);
    }
}

static void registry_leave(void) {
    __atomic_store_n(&registry_lock, 0, __ATOMIC_RELEASE);
    if (waste_wake_word(&registry_lock, 1) < 0 || waste_kernel_mutation_leave_v1()) __builtin_trap();
}

void __waste_tls_after_fork(void) {
    if (!__atomic_load_n(&registry_pid, __ATOMIC_ACQUIRE)) return;
    /* The child has only the forking thread; an inherited registry lock may
     * have been held by a vanished peer. */
    __atomic_store_n(&registry_lock, 0, __ATOMIC_RELEASE);
    registry_enter();
    registry_leave();
}

void __waste_tls_dtors_run(void) {
    if (!__atomic_load_n(&registry_pid, __ATOMIC_ACQUIRE)) return;
    if (draining) return;
    draining = 1;
    for (;;) {
        registry_enter();
        uint32_t index = tls_head;
        if (!index) { registry_leave(); break; }
        if (index > FINALIZER_RECORD_MAX) __builtin_trap();
        termination_record *record = &records[index - 1];
        if (record->owner != pthread_self() || !record->pin) __builtin_trap();
        tls_head = record->next;
        /* Claim before calling, retain the node/pin until the call returns.
         * Newly constructed TLS objects become the next items to drain. */
        void (*destructor)(void *) = record->destructor;
        void *argument = record->argument;
        registry_leave();
        destructor(argument);
        registry_enter();
        discard(record);
        registry_leave();
    }
    draining = 0;
}

static void cleanup_dispatch(int reason);
static void thread_finalize(int reason) {
    if (reason != 0 && reason != 1) __builtin_trap();
    __waste_exit_thread_finalize();
    cleanup_dispatch(reason);
    __waste_tls_dtors_run();
    __waste_keys_finalize();
}

int __waste_thread_bind_finalizer(void) {
    return tls_bind_finalizer((uint32_t)(uintptr_t)thread_finalize);
}

static int register_termination(void (*destructor)(void *), void *argument, void *dso,
        __waste_cleanup_frame *frame, uint32_t callback) {
    if (!destructor) { errno = EINVAL; return -1; }
    int status = __waste_thread_bind_finalizer();
    if (status) { errno = -status; return -1; }
    /* Repair vanished peers before admitting a lease from the bounded pool. */
    registry_enter();
    registry_leave();
    int admission = __waste_callback_admission_enter();
    int pin = tls_retain_callback((uint32_t)(uintptr_t)destructor, (uint32_t)(uintptr_t)dso);
    if (pin < 0) { __waste_callback_admission_leave(admission); errno = pin == -ENOSPC ? ENOMEM : -pin; return -1; }
    int extra_pin = callback ? tls_retain_callback(callback, 0) : 0;
    if (extra_pin < 0) {
        if (tls_release_callback((uint32_t)pin)) __builtin_trap();
        __waste_callback_admission_leave(admission);
        errno = extra_pin == -ENOSPC ? ENOMEM : -extra_pin;
        return -1;
    }
    registry_enter();
    unsigned i = 0;
    while (i < FINALIZER_RECORD_MAX && records[i].owner) i++;
    if (i == FINALIZER_RECORD_MAX || (frame && cleanup_serial == 0x3fffffu)) {
        registry_leave();
        if (tls_release_callback((uint32_t)pin)) __builtin_trap();
        if (extra_pin && tls_release_callback((uint32_t)extra_pin)) __builtin_trap();
        __waste_callback_admission_leave(admission);
        errno = ENOMEM;
        return -1;
    }
    uint32_t token = frame ? (++cleanup_serial << 10) | i : 0;
    records[i] = (termination_record){pthread_self(), destructor, argument, (uint32_t)pin,
        frame ? cleanup_head : tls_head, token, (uint32_t)extra_pin};
    if (frame) { frame->_token = token; cleanup_head = i + 1; }
    else tls_head = i + 1;
    registry_leave();
    __waste_callback_admission_leave(admission);
    return 0;
}

int __cxa_thread_atexit_impl(void (*destructor)(void *), void *argument, void *dso) {
    return register_termination(destructor, argument, dso, NULL, 0);
}

void __waste_cleanup_push(__waste_cleanup_frame *frame, void (*routine)(void *), void *argument) {
    if (!frame || frame->_token || register_termination(routine, argument, NULL, frame, 0)) __builtin_trap();
}

/* Private paired interest: child repair must release the initializer's code
 * without following an abandoned peer's stack argument. */
void __waste_cleanup_push_callback(__waste_cleanup_frame *frame, void (*routine)(void *),
        void *argument, uint32_t callback) {
    if (!frame || frame->_token || !callback ||
        register_termination(routine, argument, NULL, frame, callback)) __builtin_trap();
}

static void cleanup_pop(uint32_t token, int execute, __waste_cleanup_frame *frame) {
    registry_enter();
    uint32_t index = token & 1023u;
    termination_record *record = &records[index];
    if (!token || record->token != token || record->owner != pthread_self() || cleanup_head != index + 1)
        __builtin_trap();
    cleanup_head = record->next;
    if (frame) frame->_token = 0;
    if (!execute) { discard(record); registry_leave(); return; }
    record->next = running_cleanup;
    running_cleanup = index + 1;
    void (*routine)(void *) = record->destructor;
    void *argument = record->argument;
    registry_leave();
    routine(argument);
    registry_enter();
    if (running_cleanup != index + 1 || record->token != token) __builtin_trap();
    running_cleanup = record->next;
    discard(record);
    registry_leave();
}

void __waste_cleanup_pop(__waste_cleanup_frame *frame, int execute) {
    if (!frame) __builtin_trap();
    cleanup_pop(frame->_token, execute, frame);
}

static void cleanup_dispatch(int reason) {
    if (!__atomic_load_n(&registry_pid, __ATOMIC_ACQUIRE)) return;
    registry_enter();
    /* A manual pop callback may have ended by calling pthread_exit. Its
     * evaluator is abandoned before dispatch; drop these completed borrows. */
    while (running_cleanup) {
        if (running_cleanup > FINALIZER_RECORD_MAX) __builtin_trap();
        termination_record *record = &records[running_cleanup - 1];
        running_cleanup = record->next;
        discard(record);
    }
    registry_leave();
    for (;;) {
        registry_enter();
        uint32_t index = cleanup_head;
        if (!index) { registry_leave(); return; }
        if (index > FINALIZER_RECORD_MAX) __builtin_trap();
        termination_record *record = &records[index - 1];
        uint32_t token = record->token;
        if (!reason) {
            /* Escaping an unmatched macro scope is undefined. Do not call
             * handlers with arguments from a routine that already returned. */
            cleanup_head = record->next;
            discard(record);
            registry_leave();
        } else {
            registry_leave();
            cleanup_pop(token, 1, NULL);
        }
    }
}

int __cxa_thread_atexit(void (*destructor)(void *), void *argument, void *dso) {
    return __cxa_thread_atexit_impl(destructor, argument, dso);
}
#endif
