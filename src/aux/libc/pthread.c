#ifdef WASTE_SHARED_MEMORY_V1
#include <pthread.h>
#include "include/cancellation.h"

extern int waste_kernel_thread_create_v1(const uint32_t *, uint32_t, pthread_t *)
    __attribute__((import_module("waste_kernel"), import_name("thread_create_v1")));
extern int waste_kernel_thread_join_v1(pthread_t, void **)
    __attribute__((import_module("waste_kernel"), import_name("thread_join_v1")));
extern int waste_kernel_thread_detach_v1(pthread_t)
    __attribute__((import_module("waste_kernel"), import_name("thread_detach_v1")));
extern pthread_t waste_kernel_thread_self_v1(void)
    __attribute__((import_module("waste_kernel"), import_name("thread_self_v1")));
extern int waste_kernel_thread_sigmask_v1(int, const sigset_t *, sigset_t *)
    __attribute__((import_module("waste_kernel"), import_name("thread_sigmask_v1")));
extern int waste_kernel_thread_kill_v1(pthread_t, int)
    __attribute__((import_module("waste_kernel"), import_name("thread_kill_v1")));
extern int waste_kernel_thread_sigwait_v1(const sigset_t *, int *)
    __attribute__((import_module("waste_kernel"), import_name("thread_sigwait_v1")));
extern int waste_kernel_thread_sigwaitinfo_v1(const sigset_t *, siginfo_t *, const struct timespec *)
    __attribute__((import_module("waste_kernel"), import_name("thread_sigwaitinfo_v1")));
extern void waste_kernel_thread_exit_v1(void *)
    __attribute__((import_module("waste_kernel"), import_name("thread_exit_v1"), noreturn));
extern int waste_kernel_thread_cancel_v1(pthread_t)
    __attribute__((import_module("waste_kernel"), import_name("thread_cancel_v1")));
extern int waste_kernel_thread_cancel_state_v1(int)
    __attribute__((import_module("waste_kernel"), import_name("thread_cancel_state_v1")));
extern int waste_kernel_thread_testcancel_v1(void)
    __attribute__((import_module("waste_kernel"), import_name("thread_testcancel_v1")));

_Static_assert(sizeof(pthread_t) == 8 && sizeof(pthread_attr_t) == 32, "shared-v1 thread ABI");
_Static_assert(sizeof(siginfo_t) == 128, "signal acceptance preserves the waitid ABI");

static int valid_attr(const pthread_attr_t *attr) {
    if (!attr || attr->_words[0] != WASTE_THREAD_ATTR_MAGIC ||
        attr->_words[1] < WASTE_THREAD_STACK_MIN || attr->_words[3] > PTHREAD_CREATE_DETACHED) return 0;
    for (unsigned i = 4; i < 8; i++) if (attr->_words[i]) return 0;
    return 1;
}

int pthread_attr_init(pthread_attr_t *attr) {
    if (!attr) return EINVAL;
    *attr = (pthread_attr_t){{WASTE_THREAD_ATTR_MAGIC, WASTE_THREAD_STACK_DEFAULT,
        WASTE_THREAD_GUARD_DEFAULT, PTHREAD_CREATE_JOINABLE, 0, 0, 0, 0}};
    return 0;
}
int pthread_attr_destroy(pthread_attr_t *attr) {
    if (!valid_attr(attr)) return EINVAL;
    *attr = (pthread_attr_t){{0}};
    return 0;
}
int pthread_attr_setstacksize(pthread_attr_t *attr, size_t size) {
    if (!valid_attr(attr) || size < WASTE_THREAD_STACK_MIN) return EINVAL;
    attr->_words[1] = size;
    return 0;
}
int pthread_attr_getstacksize(const pthread_attr_t *attr, size_t *size) {
    if (!valid_attr(attr) || !size) return EINVAL;
    *size = attr->_words[1];
    return 0;
}
int pthread_attr_setguardsize(pthread_attr_t *attr, size_t size) {
    if (!valid_attr(attr)) return EINVAL;
    attr->_words[2] = size;
    return 0;
}
int pthread_attr_getguardsize(const pthread_attr_t *attr, size_t *size) {
    if (!valid_attr(attr) || !size) return EINVAL;
    *size = attr->_words[2];
    return 0;
}
int pthread_attr_setdetachstate(pthread_attr_t *attr, int state) {
    if (!valid_attr(attr) || (state != PTHREAD_CREATE_JOINABLE && state != PTHREAD_CREATE_DETACHED)) return EINVAL;
    attr->_words[3] = state;
    return 0;
}
int pthread_attr_getdetachstate(const pthread_attr_t *attr, int *state) {
    if (!valid_attr(attr) || !state) return EINVAL;
    *state = attr->_words[3];
    return 0;
}

int pthread_create(pthread_t *thread, const pthread_attr_t *attr, void *(*routine)(void *), void *argument) {
    if (!thread || !routine || (attr && !valid_attr(attr))) return EINVAL;
    uint32_t request[8] = {WASTE_THREAD_ABI_VERSION, (uint32_t)(uintptr_t)routine,
        (uint32_t)(uintptr_t)argument, attr ? attr->_words[1] : WASTE_THREAD_STACK_DEFAULT,
        attr ? attr->_words[2] : WASTE_THREAD_GUARD_DEFAULT,
        attr ? attr->_words[3] : PTHREAD_CREATE_JOINABLE, 0, 0};
    int result = waste_kernel_thread_create_v1(request, sizeof(request), thread);
    /* POSIX resource exhaustion is EAGAIN, including backing allocation. */
    return result == -ENOMEM ? EAGAIN : result < 0 ? -result : result;
}
int pthread_join(pthread_t thread, void **result) {
    pthread_testcancel();
    int status = waste_kernel_thread_join_v1(thread, result);
    if (!status) {
        /* JOIN_COMMITTED_BOUNDARY: the target has been reclaimed. Return
         * ownership to the caller before a later request can be delivered. */
        return 0;
    }
    pthread_testcancel();
    return status < 0 ? -status : status;
}
int pthread_detach(pthread_t thread) {
    int status = waste_kernel_thread_detach_v1(thread);
    return status < 0 ? -status : status;
}
pthread_t pthread_self(void) { return waste_kernel_thread_self_v1(); }
int pthread_equal(pthread_t left, pthread_t right) { return left == right; }
int pthread_sigmask(int how, const sigset_t *set, sigset_t *old) {
    int status = waste_kernel_thread_sigmask_v1(how, set, old);
    return status < 0 ? -status : status;
}
int pthread_kill(pthread_t thread, int signal) {
    int status = waste_kernel_thread_kill_v1(thread, signal);
    return status < 0 ? -status : status;
}
int pthread_cancel(pthread_t thread) {
    int status = waste_kernel_thread_cancel_v1(thread);
    return status < 0 ? -status : status;
}
int pthread_setcancelstate(int state, int *oldstate) {
    if (state != PTHREAD_CANCEL_ENABLE && state != PTHREAD_CANCEL_DISABLE) return EINVAL;
    int old = waste_kernel_thread_cancel_state_v1(state == PTHREAD_CANCEL_ENABLE);
    if (old < 0) return -old;
    if (oldstate) *oldstate = old ? PTHREAD_CANCEL_ENABLE : PTHREAD_CANCEL_DISABLE;
    return 0;
}
int pthread_setcanceltype(int type, int *oldtype) {
    if (type != PTHREAD_CANCEL_DEFERRED) return EINVAL;
    if (oldtype) *oldtype = PTHREAD_CANCEL_DEFERRED;
    return 0;
}
void pthread_testcancel(void) {
    if (waste_kernel_thread_testcancel_v1()) pthread_exit(PTHREAD_CANCELED);
}
int sigwait(const sigset_t *set, int *signal) {
    WASTE_CANCEL_POINT_BEGIN();
    int status = waste_kernel_thread_sigwait_v1(set, signal);
    if (!status) {
        /* SIGWAIT_COMMITTED_BOUNDARY: pending signal was consumed. */
        WASTE_CANCEL_POINT_COMMIT();
        return 0;
    }
    WASTE_CANCEL_POINT_END();
    return status < 0 ? -status : status;
}
int sigtimedwait(const sigset_t *set, siginfo_t *info, const struct timespec *timeout) {
    WASTE_CANCEL_POINT_BEGIN();
    int status = waste_kernel_thread_sigwaitinfo_v1(set, info, timeout);
    if (status > 0) {
        /* SIGTIMEDWAIT_COMMITTED_BOUNDARY: pending signal was consumed. */
        WASTE_CANCEL_POINT_COMMIT();
        return status;
    }
    WASTE_CANCEL_POINT_END();
    if (status < 0) { errno = -status; return -1; }
    return status;
}
int sigwaitinfo(const sigset_t *set, siginfo_t *info) {
    return sigtimedwait(set, info, NULL);
}
void pthread_exit(void *result) { waste_kernel_thread_exit_v1(result); }
#endif
