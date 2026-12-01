/* Shared-v1 once controls. No object lock survives a wait or guest callback.
 * The engine counts active initializers to serialize fork with publication. */
#ifdef WASTE_SHARED_MEMORY_V1
#include <pthread.h>
#include <waste/wait.h>
#include "include/mutation.h"

extern int once_begin(void)
    __attribute__((import_module("waste_kernel"), import_name("once_begin_v1")));
extern int once_end(void)
    __attribute__((import_module("waste_kernel"), import_name("once_end_v1")));
extern int once_wait(void)
    __attribute__((import_module("waste_kernel"), import_name("once_wait_v1")));
extern void __waste_cleanup_push_callback(__waste_cleanup_frame *, void (*)(void *), void *, uint32_t);

_Static_assert(sizeof(pthread_once_t) == 4 && _Alignof(pthread_once_t) == 4, "shared-v1 once ABI");
typedef struct { pthread_once_t *control; int claimed; } once_attempt;

static void once_abort(void *argument) {
    once_attempt *attempt = argument;
    if (!attempt->claimed) return;
    if (waste_kernel_mutation_enter_v1()) __builtin_trap();
    __atomic_store_n(attempt->control, 0, __ATOMIC_RELEASE);
    attempt->claimed = 0;
    if (once_end() || waste_wake_word((uint32_t *)attempt->control, UINT32_MAX) < 0 ||
        waste_kernel_mutation_leave_v1()) __builtin_trap();
}

int pthread_once(pthread_once_t *control, void (*routine)(void)) {
    if (!control || !routine || ((uintptr_t)control & 3u)) return EINVAL;
    if (__atomic_load_n(control, __ATOMIC_ACQUIRE) == 2) return 0;
    once_attempt attempt = {control, 0};
    __waste_cleanup_frame frame = {0};
    __waste_cleanup_push_callback(&frame, once_abort, &attempt, (uint32_t)(uintptr_t)routine);
    int result = 0;
    for (;;) {
        int state = __atomic_load_n(control, __ATOMIC_ACQUIRE);
        if (state == 2) break;
        if (state == 1) {
            int status = waste_wait_word((uint32_t *)control, 1, WASTE_WAIT_CLOCK_NONE, 0);
            if (status && status != -EAGAIN && status != -EINTR) { result = -status; break; }
            continue;
        }
        if (state != 0) { result = EINVAL; break; }
        if (waste_kernel_mutation_enter_v1()) __builtin_trap();
        if (__atomic_load_n(control, __ATOMIC_RELAXED) != 0) {
            if (waste_kernel_mutation_leave_v1()) __builtin_trap();
            continue;
        }
        int status = once_begin();
        if (status) {
            if (waste_kernel_mutation_leave_v1()) __builtin_trap();
            if (status == -EAGAIN) {
                if (once_wait()) __builtin_trap();
                continue;
            }
            result = -status;
            break;
        }
        /* Scope excludes peer claims and caught handlers between admission,
         * state publication and installation of the cleanup's ownership. */
        __atomic_store_n(control, 1, __ATOMIC_RELAXED);
        attempt.claimed = 1;
        if (waste_kernel_mutation_leave_v1()) __builtin_trap();
        routine();
        if (waste_kernel_mutation_enter_v1()) __builtin_trap();
        __atomic_store_n(control, 2, __ATOMIC_RELEASE);
        attempt.claimed = 0;
        if (once_end() || waste_wake_word((uint32_t *)control, UINT32_MAX) < 0 ||
            waste_kernel_mutation_leave_v1()) __builtin_trap();
        break;
    }
    __waste_cleanup_pop(&frame, 1);
    return result;
}
#endif
