#ifdef WASTE_SHARED_MEMORY_V1
#include <pthread.h>
#include <waste/wait.h>
#include <limits.h>

#define MUTEX_ATTR_TAG 0x57544d00u
#define MUTEX_DESTROYED UINT32_MAX

_Static_assert(sizeof(pthread_mutex_t) == 32 && _Alignof(pthread_mutex_t) == 8, "shared-v1 mutex ABI");

static int valid_attr(const pthread_mutexattr_t *attr) {
    return attr && ((unsigned)*attr & ~3u) == MUTEX_ATTR_TAG && ((unsigned)*attr & 3u) <= PTHREAD_MUTEX_RECURSIVE;
}
int pthread_mutexattr_init(pthread_mutexattr_t *attr) {
    if (!attr) return EINVAL;
    *attr = MUTEX_ATTR_TAG;
    return 0;
}
int pthread_mutexattr_destroy(pthread_mutexattr_t *attr) {
    if (!valid_attr(attr)) return EINVAL;
    *attr = 0;
    return 0;
}
int pthread_mutexattr_settype(pthread_mutexattr_t *attr, int type) {
    if (!valid_attr(attr) || type < PTHREAD_MUTEX_NORMAL || type > PTHREAD_MUTEX_RECURSIVE) return EINVAL;
    *attr = MUTEX_ATTR_TAG | (unsigned)type;
    return 0;
}
int pthread_mutexattr_gettype(const pthread_mutexattr_t *attr, int *type) {
    if (!valid_attr(attr) || !type) return EINVAL;
    *type = (unsigned)*attr & 3u;
    return 0;
}
int pthread_mutex_init(pthread_mutex_t *mutex, const pthread_mutexattr_t *attr) {
    if (!mutex || (attr && !valid_attr(attr))) return EINVAL;
    *mutex = (pthread_mutex_t)PTHREAD_MUTEX_INITIALIZER;
    mutex->_type = attr ? (unsigned)*attr & 3u : PTHREAD_MUTEX_NORMAL;
    return 0;
}
int pthread_mutex_destroy(pthread_mutex_t *mutex) {
    if (!mutex || mutex->_type > PTHREAD_MUTEX_RECURSIVE) return EINVAL;
    if (__atomic_load_n(&mutex->_waiters, __ATOMIC_SEQ_CST)) return EBUSY;
    unsigned expected = 0;
    if (__atomic_compare_exchange_n(&mutex->_state, &expected, MUTEX_DESTROYED, 0,
            __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) return 0;
    return expected == MUTEX_DESTROYED ? EINVAL : EBUSY;
}

static int acquire(pthread_mutex_t *mutex, pthread_t self) {
    unsigned expected = 0;
    if (!__atomic_compare_exchange_n(&mutex->_state, &expected, 1, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
        return expected == 1 ? EBUSY : EINVAL;
    __atomic_store_n(&mutex->_owner, self, __ATOMIC_RELAXED);
    mutex->_depth = 1;
    return 0;
}

static int lock_mutex(pthread_mutex_t *mutex, int try_only, const struct timespec *timeout) {
    if (!mutex || mutex->_type > PTHREAD_MUTEX_RECURSIVE) return EINVAL;
    pthread_t self = pthread_self();
    int status = acquire(mutex, self);
    if (status != EBUSY) return status;
    if (__atomic_load_n(&mutex->_owner, __ATOMIC_RELAXED) == self) {
        if (mutex->_type == PTHREAD_MUTEX_RECURSIVE) {
            if (mutex->_depth == UINT_MAX) return EAGAIN;
            mutex->_depth++;
            return 0;
        }
        if (!try_only && mutex->_type == PTHREAD_MUTEX_ERRORCHECK) return EDEADLK;
    }
    if (try_only) return EBUSY;
    uint64_t deadline = 0;
    int clock = WASTE_WAIT_CLOCK_NONE;
    if (timeout) {
        if (timeout->tv_nsec < 0 || timeout->tv_nsec >= 1000000000) return EINVAL;
        if (timeout->tv_sec > 0 && (uint64_t)timeout->tv_sec >
            (UINT64_MAX - (uint64_t)timeout->tv_nsec) / 1000000000) return EOVERFLOW;
        deadline = timeout->tv_sec < 0 ? 0 : (uint64_t)timeout->tv_sec * 1000000000 + timeout->tv_nsec;
        clock = WASTE_WAIT_CLOCK_REALTIME;
    }
    __atomic_add_fetch(&mutex->_waiters, 1, __ATOMIC_SEQ_CST);
    for (;;) {
        status = acquire(mutex, self);
        if (status != EBUSY) break;
        int waited = waste_wait_word(&mutex->_state, 1, clock, deadline);
        if (waited && waited != -EAGAIN && waited != -EINTR) { status = -waited; break; }
    }
    __atomic_sub_fetch(&mutex->_waiters, 1, __ATOMIC_SEQ_CST);
    return status;
}

int pthread_mutex_lock(pthread_mutex_t *mutex) { return lock_mutex(mutex, 0, 0); }
int pthread_mutex_trylock(pthread_mutex_t *mutex) { return lock_mutex(mutex, 1, 0); }
int pthread_mutex_timedlock(pthread_mutex_t *mutex, const struct timespec *deadline) {
    if (!deadline) return EINVAL;
    return lock_mutex(mutex, 0, deadline);
}
int pthread_mutex_unlock(pthread_mutex_t *mutex) {
    if (!mutex || mutex->_type > PTHREAD_MUTEX_RECURSIVE ||
        __atomic_load_n(&mutex->_state, __ATOMIC_RELAXED) == MUTEX_DESTROYED) return EINVAL;
    if (__atomic_load_n(&mutex->_state, __ATOMIC_RELAXED) != 1 ||
        __atomic_load_n(&mutex->_owner, __ATOMIC_RELAXED) != pthread_self()) return EPERM;
    if (mutex->_depth > 1) { mutex->_depth--; return 0; }
    mutex->_depth = 0;
    __atomic_store_n(&mutex->_owner, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&mutex->_state, 0, __ATOMIC_RELEASE);
    /* Always wake: no stale waiter-count observation may lose the last wake.
     * Compare/enqueue and this wake use one engine queue and memory identity. */
    int status = waste_wake_word(&mutex->_state, 1);
    return status < 0 ? -status : 0;
}

/* Child-side repair for libc-private mutexes only. Application mutexes retain
 * their copied state and ownership exactly as POSIX requires. */
__attribute__((visibility("hidden")))
void __waste_mutex_after_fork(pthread_mutex_t *mutex, pthread_t survivor) {
    if (!mutex) return;
    if (__atomic_load_n(&mutex->_state, __ATOMIC_RELAXED) != 1) {
        /* Unlock publishes the free state before waking queued peers. A
         * snapshot here still carries their references even though the
         * private mutex has no owner. None of those peers survives. */
        __atomic_store_n(&mutex->_waiters, 0, __ATOMIC_RELAXED);
        return;
    }
    if (__atomic_load_n(&mutex->_owner, __ATOMIC_RELAXED) != survivor) {
        mutex->_depth = 0;
        __atomic_store_n(&mutex->_owner, 0, __ATOMIC_RELAXED);
        __atomic_store_n(&mutex->_waiters, 0, __ATOMIC_RELAXED);
        __atomic_store_n(&mutex->_state, 0, __ATOMIC_RELEASE);
    } else {
        /* No peer waiters survive. Keep the calling thread's recursive depth. */
        __atomic_store_n(&mutex->_waiters, 0, __ATOMIC_RELAXED);
    }
}
#endif
