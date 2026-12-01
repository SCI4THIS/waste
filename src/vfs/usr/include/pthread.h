#ifndef WASTE_PTHREAD_H
#define WASTE_PTHREAD_H

#include <waste/abi/availability.h>

#include <signal.h>
#include <errno.h>
#include <time.h>
#include <stddef.h>
#include <stdint.h>
#include <waste/abi/thread.h>

typedef unsigned int pthread_key_t;
typedef int pthread_once_t;
#ifdef WASTE_SHARED_MEMORY_V1
typedef struct {
  uint32_t _state, _type;
  uint64_t _owner;
  uint32_t _depth, _waiters, _reserved[2];
} pthread_mutex_t;
#else
typedef struct { unsigned long _words[8]; } pthread_mutex_t;
#endif
typedef int pthread_mutexattr_t;
#ifdef WASTE_SHARED_MEMORY_V1
typedef struct {
  uint32_t _state, _clock, _head, _tail, _active, _mutex, _reserved[2];
} pthread_cond_t;
#else
typedef struct { unsigned long _words[8]; } pthread_cond_t;
#endif
typedef int pthread_condattr_t;
#ifdef WASTE_SHARED_MEMORY_V1
typedef struct {
  uint64_t _writer;
  uint32_t _state, _readers, _head, _tail, _waiting, _reserved;
} pthread_rwlock_t;
#else
typedef struct { unsigned long _words[8]; } pthread_rwlock_t;
#endif
typedef int pthread_rwlockattr_t;

#ifdef WASTE_SHARED_MEMORY_V1
#define PTHREAD_MUTEX_INITIALIZER {0, 0, 0, 0, 0, {0, 0}}
#else
#define PTHREAD_MUTEX_INITIALIZER { { 0 } }
#endif
#ifdef WASTE_SHARED_MEMORY_V1
#define PTHREAD_COND_INITIALIZER {0, 0, 0, 0, 0, 0, {0, 0}}
#else
#define PTHREAD_COND_INITIALIZER { { 0 } }
#endif
#define PTHREAD_ONCE_INIT 0
#ifdef WASTE_SHARED_MEMORY_V1
#define PTHREAD_RWLOCK_INITIALIZER {0, 0, 0, 0, 0, 0, 0}
#else
#define PTHREAD_RWLOCK_INITIALIZER {{0}}
#endif
#define PTHREAD_CREATE_JOINABLE 0
#define PTHREAD_CREATE_DETACHED 1
#define PTHREAD_MUTEX_STALLED 0
#define PTHREAD_MUTEX_ROBUST 1
#define PTHREAD_MUTEX_DEFAULT 0
#define PTHREAD_MUTEX_NORMAL 0
#define PTHREAD_MUTEX_ERRORCHECK 1
#define PTHREAD_MUTEX_RECURSIVE 2
#define PTHREAD_PROCESS_PRIVATE 0
#define PTHREAD_PROCESS_SHARED 1
#define PTHREAD_CANCEL_ENABLE 0
#define PTHREAD_CANCEL_DISABLE 1
#define PTHREAD_CANCEL_DEFERRED 0
#define PTHREAD_CANCEL_ASYNCHRONOUS 1
#define PTHREAD_CANCELED ((void *)(intptr_t)-1)

#ifdef __cplusplus
extern "C" {
#endif

int pthread_mutex_init(pthread_mutex_t *, const pthread_mutexattr_t *);
int pthread_mutex_destroy(pthread_mutex_t *);
int pthread_mutex_lock(pthread_mutex_t *);
int pthread_mutex_unlock(pthread_mutex_t *);
int pthread_mutex_trylock(pthread_mutex_t *);
#ifdef WASTE_SHARED_MEMORY_V1
#define WASTE_PTHREAD_MUTEX_EXT
#else
#define WASTE_PTHREAD_MUTEX_EXT WASTE_UNAVAILABLE("Mutex attributes and timed locking require shared-v1")
#endif
int pthread_mutex_timedlock(pthread_mutex_t *, const struct timespec *) WASTE_PTHREAD_MUTEX_EXT;
int pthread_mutexattr_init(pthread_mutexattr_t *) WASTE_PTHREAD_MUTEX_EXT;
int pthread_mutexattr_destroy(pthread_mutexattr_t *) WASTE_PTHREAD_MUTEX_EXT;
int pthread_mutexattr_settype(pthread_mutexattr_t *, int) WASTE_PTHREAD_MUTEX_EXT;
int pthread_mutexattr_gettype(const pthread_mutexattr_t *, int *) WASTE_PTHREAD_MUTEX_EXT;
#undef WASTE_PTHREAD_MUTEX_EXT
#ifdef WASTE_SHARED_MEMORY_V1
#define WASTE_PTHREAD_COND
#else
#define WASTE_PTHREAD_COND WASTE_UNAVAILABLE("Condition variables require shared-v1")
#endif
int pthread_cond_init(pthread_cond_t *, const pthread_condattr_t *) WASTE_PTHREAD_COND;
int pthread_cond_destroy(pthread_cond_t *) WASTE_PTHREAD_COND;
int pthread_cond_signal(pthread_cond_t *) WASTE_PTHREAD_COND;
int pthread_cond_broadcast(pthread_cond_t *) WASTE_PTHREAD_COND;
int pthread_cond_wait(pthread_cond_t *, pthread_mutex_t *) WASTE_PTHREAD_COND;
int pthread_cond_timedwait(pthread_cond_t *, pthread_mutex_t *, const struct timespec *) WASTE_PTHREAD_COND;
int pthread_cond_clockwait(pthread_cond_t *, pthread_mutex_t *, clockid_t, const struct timespec *) WASTE_PTHREAD_COND;
int pthread_condattr_init(pthread_condattr_t *) WASTE_PTHREAD_COND;
int pthread_condattr_destroy(pthread_condattr_t *) WASTE_PTHREAD_COND;
int pthread_condattr_getclock(const pthread_condattr_t *, clockid_t *) WASTE_PTHREAD_COND;
int pthread_condattr_setclock(pthread_condattr_t *, clockid_t) WASTE_PTHREAD_COND;
int pthread_condattr_getpshared(const pthread_condattr_t *, int *) WASTE_PTHREAD_COND;
int pthread_condattr_setpshared(pthread_condattr_t *, int) WASTE_PTHREAD_COND;
#undef WASTE_PTHREAD_COND
#ifdef WASTE_SHARED_MEMORY_V1
#define WASTE_PTHREAD_RWLOCK
#else
#define WASTE_PTHREAD_RWLOCK WASTE_UNAVAILABLE("Read/write locks require the shared-v1 guest profile")
#endif
int pthread_rwlock_init(pthread_rwlock_t *, const pthread_rwlockattr_t *) WASTE_PTHREAD_RWLOCK;
int pthread_rwlock_destroy(pthread_rwlock_t *) WASTE_PTHREAD_RWLOCK;
int pthread_rwlock_rdlock(pthread_rwlock_t *) WASTE_PTHREAD_RWLOCK;
int pthread_rwlock_wrlock(pthread_rwlock_t *) WASTE_PTHREAD_RWLOCK;
int pthread_rwlock_tryrdlock(pthread_rwlock_t *) WASTE_PTHREAD_RWLOCK;
int pthread_rwlock_trywrlock(pthread_rwlock_t *) WASTE_PTHREAD_RWLOCK;
int pthread_rwlock_timedrdlock(pthread_rwlock_t *, const struct timespec *) WASTE_PTHREAD_RWLOCK;
int pthread_rwlock_timedwrlock(pthread_rwlock_t *, const struct timespec *) WASTE_PTHREAD_RWLOCK;
int pthread_rwlock_unlock(pthread_rwlock_t *) WASTE_PTHREAD_RWLOCK;
int pthread_rwlockattr_init(pthread_rwlockattr_t *) WASTE_PTHREAD_RWLOCK;
int pthread_rwlockattr_destroy(pthread_rwlockattr_t *) WASTE_PTHREAD_RWLOCK;
int pthread_rwlockattr_getpshared(const pthread_rwlockattr_t *, int *) WASTE_PTHREAD_RWLOCK;
int pthread_rwlockattr_setpshared(pthread_rwlockattr_t *, int) WASTE_PTHREAD_RWLOCK;
#undef WASTE_PTHREAD_RWLOCK
int pthread_rwlockattr_setkind_np(pthread_rwlockattr_t *, int) WASTE_UNAVAILABLE("No WASTE runtime provider; declaration only, not a supported guest capability");
#ifdef WASTE_SHARED_MEMORY_V1
#define WASTE_PTHREAD_LIFECYCLE
#define PTHREAD_STACK_MIN WASTE_THREAD_STACK_MIN
#else
#define WASTE_PTHREAD_LIFECYCLE WASTE_UNAVAILABLE("Pthread lifecycle requires the shared-v1 guest profile")
#endif
int pthread_create(pthread_t *, const pthread_attr_t *, void *(*)(void *), void *) WASTE_PTHREAD_LIFECYCLE;
int pthread_join(pthread_t, void **) WASTE_PTHREAD_LIFECYCLE;
int pthread_detach(pthread_t) WASTE_PTHREAD_LIFECYCLE;
pthread_t pthread_self(void) WASTE_PTHREAD_LIFECYCLE;
int pthread_equal(pthread_t, pthread_t) WASTE_PTHREAD_LIFECYCLE;
int pthread_sigmask(int, const sigset_t *, sigset_t *) WASTE_PTHREAD_LIFECYCLE;
int pthread_kill(pthread_t, int) WASTE_PTHREAD_LIFECYCLE;
int pthread_cancel(pthread_t) WASTE_PTHREAD_LIFECYCLE;
int pthread_setcancelstate(int, int *) WASTE_PTHREAD_LIFECYCLE;
int pthread_setcanceltype(int, int *) WASTE_PTHREAD_LIFECYCLE;
void pthread_testcancel(void) WASTE_PTHREAD_LIFECYCLE;
void pthread_exit(void *) __attribute__((noreturn)) WASTE_PTHREAD_LIFECYCLE;
int pthread_attr_init(pthread_attr_t *) WASTE_PTHREAD_LIFECYCLE;
int pthread_attr_destroy(pthread_attr_t *) WASTE_PTHREAD_LIFECYCLE;
int pthread_attr_setstacksize(pthread_attr_t *, size_t) WASTE_PTHREAD_LIFECYCLE;
int pthread_attr_getstacksize(const pthread_attr_t *, size_t *) WASTE_PTHREAD_LIFECYCLE;
int pthread_attr_setguardsize(pthread_attr_t *, size_t) WASTE_PTHREAD_LIFECYCLE;
int pthread_attr_getguardsize(const pthread_attr_t *, size_t *) WASTE_PTHREAD_LIFECYCLE;
int pthread_attr_setdetachstate(pthread_attr_t *, int) WASTE_PTHREAD_LIFECYCLE;
int pthread_attr_getdetachstate(const pthread_attr_t *, int *) WASTE_PTHREAD_LIFECYCLE;
#undef WASTE_PTHREAD_LIFECYCLE
#ifdef WASTE_SHARED_MEMORY_V1
#define WASTE_PTHREAD_KEYS
#define PTHREAD_KEYS_MAX WASTE_THREAD_KEYS_MAX
#define PTHREAD_DESTRUCTOR_ITERATIONS WASTE_THREAD_DESTRUCTOR_ITERATIONS
#else
#define WASTE_PTHREAD_KEYS WASTE_UNAVAILABLE("Pthread keys require the shared-v1 guest profile")
#endif
int pthread_key_create(pthread_key_t *, void (*)(void *)) WASTE_PTHREAD_KEYS;
int pthread_key_delete(pthread_key_t) WASTE_PTHREAD_KEYS;
void *pthread_getspecific(pthread_key_t) WASTE_PTHREAD_KEYS;
int pthread_setspecific(pthread_key_t, const void *) WASTE_PTHREAD_KEYS;
#undef WASTE_PTHREAD_KEYS
/* Paired lexical macros; the token is private to shared-v1 libc. */
typedef struct { uint32_t _token; } __waste_cleanup_frame;
#ifdef WASTE_SHARED_MEMORY_V1
#define WASTE_PTHREAD_CLEANUP
#else
#define WASTE_PTHREAD_CLEANUP WASTE_UNAVAILABLE("Pthread cleanup handlers require the shared-v1 guest profile")
#endif
void __waste_cleanup_push(__waste_cleanup_frame *, void (*)(void *), void *) WASTE_PTHREAD_CLEANUP;
void __waste_cleanup_pop(__waste_cleanup_frame *, int) WASTE_PTHREAD_CLEANUP;
#undef WASTE_PTHREAD_CLEANUP
#define pthread_cleanup_push(routine, argument) \
    do { __waste_cleanup_frame __waste_cleanup_scope = {0}; \
         __waste_cleanup_push(&__waste_cleanup_scope, (routine), (argument));
#define pthread_cleanup_pop(execute) \
         __waste_cleanup_pop(&__waste_cleanup_scope, (execute)); } while (0)

#ifdef WASTE_SHARED_MEMORY_V1
int pthread_once(pthread_once_t *, void (*)(void));
#else
int pthread_once(pthread_once_t *, void (*)(void)) WASTE_UNAVAILABLE("Pthread once requires the shared-v1 guest profile");
#endif

#ifdef WASTE_SHARED_MEMORY_V1
int pthread_atfork(void (*)(void), void (*)(void), void (*)(void));
#else
int pthread_atfork(void (*)(void), void (*)(void), void (*)(void))
    WASTE_UNAVAILABLE("pthread_atfork requires the shared-v1 guest profile");
#endif

#ifdef __cplusplus
}
#endif

#endif
