/* Process-private shared-v1 conditions. Queue publication and mutex release
 * share a short engine mutation scope. Per-waiter words make notification
 * durable before the kernel compare/enqueue, without a wrapping sequence.
 * No allocation or guest callback runs while an object lock is held. */
#ifdef WASTE_SHARED_MEMORY_V1
#include <pthread.h>
#include <waste/wait.h>
#include <limits.h>
#include "include/mutation.h"
#include "include/cancellation.h"

#define CONDITION_ATTR_TAG 0x57544300u
#define CONDITION_DESTROYED UINT32_MAX
typedef struct condition_waiter {
    struct condition_waiter *previous, *next;
    struct condition_waiter *active_previous, *active_next;
    pthread_cond_t *condition;
    uint32_t state, queued, signaled, tracked;
} condition_waiter;
/* A notified waiter may resume after the condition has been destroyed/freed.
 * Use an image-owned guard to inspect its own word before touching the
 * condition. A mutex stored in the condition cannot provide that lifetime. */
static uint32_t conditions_lock;
static condition_waiter *active_waiters;

_Static_assert(sizeof(pthread_cond_t)==32 && _Alignof(pthread_cond_t)==4,"shared-v1 condition ABI");

static int valid_attr(const pthread_condattr_t *attr) {
    return attr && ((unsigned)*attr & ~1u)==CONDITION_ATTR_TAG;
}
int pthread_condattr_init(pthread_condattr_t *attr) {
    if(!attr)return EINVAL;
    *attr=CONDITION_ATTR_TAG;return 0;
}
int pthread_condattr_destroy(pthread_condattr_t *attr) {
    if(!valid_attr(attr))return EINVAL;
    *attr=0;return 0;
}
int pthread_condattr_getclock(const pthread_condattr_t *attr,clockid_t *clock) {
    if(!valid_attr(attr)||!clock)return EINVAL;
    *clock=(unsigned)*attr & 1u;return 0;
}
int pthread_condattr_setclock(pthread_condattr_t *attr,clockid_t clock) {
    if(!valid_attr(attr)||(clock!=CLOCK_REALTIME&&clock!=CLOCK_MONOTONIC))return EINVAL;
    *attr=CONDITION_ATTR_TAG | (unsigned)clock;return 0;
}
int pthread_condattr_getpshared(const pthread_condattr_t *attr,int *shared) {
    if(!valid_attr(attr)||!shared)return EINVAL;
    *shared=PTHREAD_PROCESS_PRIVATE;return 0;
}
int pthread_condattr_setpshared(pthread_condattr_t *attr,int shared) {
    if(!valid_attr(attr)||(shared!=PTHREAD_PROCESS_PRIVATE&&shared!=PTHREAD_PROCESS_SHARED))return EINVAL;
    return shared==PTHREAD_PROCESS_PRIVATE ? 0 : ENOTSUP;
}
int pthread_cond_init(pthread_cond_t *condition,const pthread_condattr_t *attr) {
    if(!condition||(attr&&!valid_attr(attr)))return EINVAL;
    *condition=(pthread_cond_t)PTHREAD_COND_INITIALIZER;
    condition->_clock=attr ? (unsigned)*attr & 1u : CLOCK_REALTIME;
    return 0;
}

/* The lock is never retained across waits. Enter before CAS so no caught
 * handler can interrupt the same thread between ownership and deferral. */
static void conditions_enter(void) {
    for(;;){
        if(waste_kernel_mutation_enter_v1())__builtin_trap();
        unsigned expected=0;
        if(__atomic_compare_exchange_n(&conditions_lock,&expected,1,0,__ATOMIC_ACQUIRE,__ATOMIC_RELAXED))return;
        if(waste_kernel_mutation_leave_v1())__builtin_trap();
        if(expected!=1)__builtin_trap();
        int status=waste_wait_word(&conditions_lock,1,WASTE_WAIT_CLOCK_NONE,0);
        if(status && status!=-EAGAIN && status!=-EINTR)__builtin_trap();
    }
}
static void conditions_leave(void) {
    __atomic_store_n(&conditions_lock,0,__ATOMIC_RELEASE);
    if(waste_wake_word(&conditions_lock,1)<0 || waste_kernel_mutation_leave_v1())__builtin_trap();
}
static int condition_enter(pthread_cond_t *condition) {
    if(!condition)return EINVAL;
    conditions_enter();
    if(condition->_state || condition->_clock>CLOCK_MONOTONIC){conditions_leave();return EINVAL;}
    return 0;
}
static void condition_leave(pthread_cond_t *condition) {
    (void)condition;conditions_leave();
}
static void remove_waiter(pthread_cond_t *condition,condition_waiter *waiter) {
    if(waiter->previous)waiter->previous->next=waiter->next;
    else condition->_head=(uint32_t)(uintptr_t)waiter->next;
    if(waiter->next)waiter->next->previous=waiter->previous;
    else condition->_tail=(uint32_t)(uintptr_t)waiter->previous;
    waiter->queued=0;
    condition->_active--;
    if(!condition->_head)condition->_mutex=0;
}
static void track_waiter(condition_waiter *waiter,pthread_cond_t *condition) {
    waiter->condition=condition;
    waiter->active_previous=NULL;
    waiter->active_next=active_waiters;
    if(active_waiters)active_waiters->active_previous=waiter;
    active_waiters=waiter;
    waiter->tracked=1;
}
static void untrack_waiter(condition_waiter *waiter) {
    if(!waiter->tracked)return;
    if(waiter->active_previous)waiter->active_previous->active_next=waiter->active_next;
    else active_waiters=waiter->active_next;
    if(waiter->active_next)waiter->active_next->active_previous=waiter->active_previous;
    waiter->active_previous=waiter->active_next=NULL;
    waiter->condition=NULL;
    waiter->tracked=0;
}
/* Only the forking thread survives in the child. Discard condition queue
 * nodes borrowed from vanished peer stacks and reset this libc-private lock
 * before user child handlers can touch condition variables. */
void __waste_condition_after_fork(void) {
    condition_waiter *waiter=active_waiters;
    while(waiter){
        condition_waiter *next=waiter->active_next;
        if(waiter->queued){
            pthread_cond_t *condition=waiter->condition;
            condition->_head=condition->_tail=condition->_active=condition->_mutex=0;
        }
        waiter->queued=0;
        waiter->tracked=0;
        __atomic_store_n(&waiter->state,3,__ATOMIC_RELEASE);
        waiter->active_previous=waiter->active_next=NULL;
        waiter->condition=NULL;
        waiter=next;
    }
    active_waiters=NULL;
    __atomic_store_n(&conditions_lock,0,__ATOMIC_RELEASE);
}
int pthread_cond_destroy(pthread_cond_t *condition) {
    int status=condition_enter(condition);
    if(status)return status;
    if(condition->_active || condition->_head){condition_leave(condition);return EBUSY;}
    for(condition_waiter *waiter=active_waiters;waiter;waiter=waiter->active_next)
        if(waiter->condition==condition)waiter->condition=NULL;
    condition->_state=CONDITION_DESTROYED;
    conditions_leave();
    return 0;
}
static int notify_locked(pthread_cond_t *condition,int all) {
    int status=0;
    while(condition->_head){
        condition_waiter *waiter=(condition_waiter *)(uintptr_t)condition->_head;
        remove_waiter(condition,waiter);
        if(!all)waiter->signaled=1;
        __atomic_store_n(&waiter->state,2,__ATOMIC_RELEASE);
        /* Wake before dropping the object lock: the waiter cannot reclaim
         * its stack word while a notifier still has a borrowed pointer. */
        int woke=waste_wake_word(&waiter->state,1);
        if(woke<0){status=-woke;break;}
        if(!all)break;
    }
    return status;
}
static int notify(pthread_cond_t *condition,int all) {
    int status=condition_enter(condition);
    if(status)return status;
    status=notify_locked(condition,all);
    condition_leave(condition);return status;
}
static void wait_cleanup(void *argument) {
    condition_waiter *waiter=argument;
    conditions_enter();
    pthread_cond_t *condition=waiter->condition;
    uint32_t signaled=waiter->signaled;
    untrack_waiter(waiter);
    if(signaled && condition && !condition->_state && condition->_clock<=CLOCK_MONOTONIC)
        (void)notify_locked(condition,0);
    conditions_leave();
}
int pthread_cond_signal(pthread_cond_t *condition){return notify(condition,0);}
int pthread_cond_broadcast(pthread_cond_t *condition){return notify(condition,1);}

static int wait_condition(pthread_cond_t *condition,pthread_mutex_t *mutex,
        const struct timespec *timeout,int clock_override) {
    pthread_testcancel();
    uint64_t deadline=0;
    if(clock_override!=-1 && clock_override!=CLOCK_REALTIME &&
       clock_override!=CLOCK_MONOTONIC)return EINVAL;
    if(timeout){
        if(timeout->tv_nsec<0||timeout->tv_nsec>=1000000000)return EINVAL;
        if(timeout->tv_sec>0 && (uint64_t)timeout->tv_sec>(UINT64_MAX-(uint64_t)timeout->tv_nsec)/1000000000)
            return EOVERFLOW;
        if(timeout->tv_sec>=0)deadline=(uint64_t)timeout->tv_sec*1000000000+(uint64_t)timeout->tv_nsec;
    }
    if(!mutex || mutex->_type>PTHREAD_MUTEX_RECURSIVE)return EINVAL;
    pthread_t self=pthread_self();
    int status=condition_enter(condition);
    if(status)return status;
    if(__atomic_load_n(&mutex->_state,__ATOMIC_RELAXED)!=1 ||
       __atomic_load_n(&mutex->_owner,__ATOMIC_RELAXED)!=self){condition_leave(condition);return EPERM;}
    if(condition->_head && condition->_mutex!=(uint32_t)(uintptr_t)mutex){condition_leave(condition);return EINVAL;}
    if(condition->_active==UINT_MAX){condition_leave(condition);return EAGAIN;}
    condition_waiter waiter={
        .previous=(condition_waiter *)(uintptr_t)condition->_tail,
        .state=1,.queued=1
    };
    if(waiter.previous)waiter.previous->next=&waiter;
    else condition->_head=(uint32_t)(uintptr_t)&waiter;
    condition->_tail=(uint32_t)(uintptr_t)&waiter;
    condition->_mutex=(uint32_t)(uintptr_t)mutex;
    condition->_active++;
    track_waiter(&waiter,condition);
    int wait_clock=clock_override==-1 ? condition->_clock : clock_override;
    int clock=timeout ? (wait_clock==CLOCK_REALTIME ? WASTE_WAIT_CLOCK_REALTIME : WASTE_WAIT_CLOCK_MONOTONIC) : WASTE_WAIT_CLOCK_NONE;
    status=pthread_mutex_unlock(mutex);
    if(status){
        remove_waiter(condition,&waiter);
        untrack_waiter(&waiter);
        condition_leave(condition);return status;
    }
    condition_leave(condition);
    /* CONDITION_PARK_BOUNDARY: the waiter is published and the mutex released.
     * A signal here must be retained even before its kernel wait is enrolled. */
    int outcome=0;
    pthread_cleanup_push(wait_cleanup,&waiter);
    waste_cancel_wait_set(1);
    for(;;){
        if(__atomic_load_n(&waiter.state,__ATOMIC_ACQUIRE)!=1)break;
        int waited=waste_wait_word(&waiter.state,1,clock,deadline);
        if(waited && waited!=-EAGAIN && waited!=-EINTR){status=-waited;break;}
    }
    waste_cancel_wait_set(0);
    conditions_enter();
    if(__atomic_load_n(&waiter.state,__ATOMIC_ACQUIRE)==2)status=0;
    else {
        /* An unclaimed node still owns the condition reference, so destroy
         * must return EBUSY. Serialize its timeout/removal against signal. */
        remove_waiter(condition,&waiter);
        __atomic_store_n(&waiter.state,3,__ATOMIC_RELEASE);
    }
    if(status || !waiter.signaled)untrack_waiter(&waiter);
    conditions_leave();
    /* CONDITION_REACQUIRE_BOUNDARY: no condition access is permitted beyond
     * this point; another thread may already have destroyed/reused it. */
    int acquired=pthread_mutex_lock(mutex);
    if(!acquired)pthread_testcancel();
    if(waiter.tracked){
        conditions_enter();
        untrack_waiter(&waiter);
        conditions_leave();
    }
    outcome=acquired ? acquired : status;
    pthread_cleanup_pop(0);
    return outcome;
}
int pthread_cond_wait(pthread_cond_t *condition,pthread_mutex_t *mutex){return wait_condition(condition,mutex,NULL,-1);}
int pthread_cond_timedwait(pthread_cond_t *condition,pthread_mutex_t *mutex,const struct timespec *timeout){
    if(!timeout)return EINVAL;
    return wait_condition(condition,mutex,timeout,-1);
}
int pthread_cond_clockwait(pthread_cond_t *condition,pthread_mutex_t *mutex,
        clockid_t clock_id,const struct timespec *timeout){
    if(!timeout)return EINVAL;
    return wait_condition(condition,mutex,timeout,clock_id);
}
#endif
