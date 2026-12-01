/* Process-private read/write locks. Image-owned records keep queues and read
 * ownership independent of thread stacks/TLS. All metadata is protected by a
 * short mutation scope; no allocation, callback or blocking import runs in it. */
#ifdef WASTE_SHARED_MEMORY_V1
#include <pthread.h>
#include <waste/wait.h>
#include <limits.h>
#include <unistd.h>
#include "include/cancellation.h"
#include "include/mutation.h"

#define RWLOCK_ATTR_TAG 0x57545200u
#define RWLOCK_DEAD UINT32_MAX
#define READ_OWNER_MAX 1024
#define RW_WAITING 1u
#define RW_GRANTED 2u
typedef struct {
    pthread_t tid;
    pthread_rwlock_t *lock;
    uint32_t depth;
} read_owner;
typedef struct {
    pthread_t tid;
    pthread_rwlock_t *lock;
    uint32_t previous, next, state, reader, holder;
} rw_waiter;
static read_owner owners[READ_OWNER_MAX];
static rw_waiter waiters[WASTE_THREAD_MAX];
static uint32_t registry_lock, registry_pid;
_Static_assert(sizeof(pthread_rwlock_t)==32 && _Alignof(pthread_rwlock_t)==8,"shared-v1 rwlock ABI");
_Static_assert(sizeof(read_owner)==16 && sizeof(rw_waiter)==32,"wasm32 rwlock registry layout");

static int valid(const pthread_rwlock_t *lock) { return lock && !((uintptr_t)lock & 7u); }
static int valid_attr(const pthread_rwlockattr_t *attr) { return attr && (unsigned)*attr==RWLOCK_ATTR_TAG; }
int pthread_rwlockattr_init(pthread_rwlockattr_t *attr) {
    if(!attr)return EINVAL;
    *attr=RWLOCK_ATTR_TAG;return 0;
}
int pthread_rwlockattr_destroy(pthread_rwlockattr_t *attr) {
    if(!valid_attr(attr))return EINVAL;
    *attr=0;return 0;
}
int pthread_rwlockattr_getpshared(const pthread_rwlockattr_t *attr,int *shared) {
    if(!valid_attr(attr)||!shared)return EINVAL;
    *shared=PTHREAD_PROCESS_PRIVATE;return 0;
}
int pthread_rwlockattr_setpshared(pthread_rwlockattr_t *attr,int shared) {
    if(!valid_attr(attr)||(shared!=PTHREAD_PROCESS_PRIVATE && shared!=PTHREAD_PROCESS_SHARED))return EINVAL;
    return shared==PTHREAD_PROCESS_PRIVATE ? 0 : ENOTSUP;
}
int pthread_rwlock_init(pthread_rwlock_t *lock,const pthread_rwlockattr_t *attr) {
    if(!valid(lock)||(attr&&!valid_attr(attr)))return EINVAL;
    *lock=(pthread_rwlock_t)PTHREAD_RWLOCK_INITIALIZER;return 0;
}
static void unlink_waiter(pthread_rwlock_t *lock,rw_waiter *waiter) {
    if(waiter->previous)waiters[waiter->previous-1].next=waiter->next;
    else lock->_head=waiter->next;
    if(waiter->next)waiters[waiter->next-1].previous=waiter->previous;
    else lock->_tail=waiter->previous;
    waiter->previous=waiter->next=0;
}
static void registry_enter(void) {
    for(;;){
        if(waste_kernel_mutation_enter_v1())__builtin_trap();
        unsigned expected=0;
        if(__atomic_compare_exchange_n(&registry_lock,&expected,1,0,__ATOMIC_ACQUIRE,__ATOMIC_RELAXED))break;
        if(waste_kernel_mutation_leave_v1())__builtin_trap();
        if(expected!=1)__builtin_trap();
        int status=waste_wait_word(&registry_lock,1,WASTE_WAIT_CLOCK_NONE,0);
        if(status && status!=-EAGAIN && status!=-EINTR)__builtin_trap();
    }
    uint32_t pid=(uint32_t)getpid();
    if(registry_pid!=pid){
        pthread_t survivor=pthread_self();
        for(unsigned i=0;i<WASTE_THREAD_MAX;i++){
            rw_waiter *waiter=&waiters[i];
            if(!waiter->tid || waiter->tid==survivor)continue;
            /* Held application locks keep their original ownership. Only
             * vanished wait operations and unclaimed read slots disappear. */
            if(waiter->state==RW_WAITING)unlink_waiter(waiter->lock,waiter);
            __atomic_sub_fetch(&waiter->lock->_waiting,1,__ATOMIC_RELEASE);
            if(waiter->holder && !owners[waiter->holder-1].depth)
                owners[waiter->holder-1]=(read_owner){0};
            *waiter=(rw_waiter){0};
        }
        registry_pid=pid;
    }
}
static void registry_leave(void) {
    __atomic_store_n(&registry_lock,0,__ATOMIC_RELEASE);
    if(waste_wake_word(&registry_lock,1)<0 || waste_kernel_mutation_leave_v1())__builtin_trap();
}
void __waste_rwlocks_after_fork(void) {
    if (!__atomic_load_n(&registry_pid, __ATOMIC_ACQUIRE)) return;
    /* Preserve application rwlock ownership records, but discard the private
     * metadata lock possibly owned by a vanished peer. registry_enter removes
     * only that peer's queued wait operations. */
    __atomic_store_n(&registry_lock, 0, __ATOMIC_RELEASE);
    registry_enter();
    registry_leave();
}
static unsigned find_owner(pthread_rwlock_t *lock,pthread_t tid) {
    for(unsigned i=0;i<READ_OWNER_MAX;i++)if(owners[i].lock==lock && owners[i].tid==tid)return i+1;
    return 0;
}
static unsigned reserve_owner(pthread_rwlock_t *lock,pthread_t tid) {
    for(unsigned i=0;i<READ_OWNER_MAX;i++)if(!owners[i].tid){
        owners[i]=(read_owner){tid,lock,0};return i+1;
    }
    return 0;
}
static void grant_waiters(pthread_rwlock_t *lock) {
    if(lock->_writer)return;
    while(lock->_head){
        rw_waiter *waiter=&waiters[lock->_head-1];
        if(!waiter->reader && lock->_readers)return;
        unlink_waiter(lock,waiter);
        uint32_t result=RW_GRANTED;
        if(waiter->reader){
            if(lock->_readers==UINT32_MAX)result=RW_GRANTED+EAGAIN;
            else { lock->_readers++;owners[waiter->holder-1].depth=1; }
        }else lock->_writer=waiter->tid;
        __atomic_store_n(&waiter->state,result,__ATOMIC_RELEASE);
        if(waste_wake_word(&waiter->state,1)<0)__builtin_trap();
        if(!waiter->reader)return;
    }
}

typedef struct {
    unsigned index, holder, reader, acquired;
    pthread_rwlock_t *lock;
} rw_cancel_context;

/* A cancellation can race a wake that has already granted the waiter. Remove
 * the queue record and undo that grant before allowing successors to proceed. */
static void cancel_rw_wait(void *argument) {
    rw_cancel_context *context = argument;
    rw_waiter *waiter = &waiters[context->index];
    pthread_rwlock_t *lock = context->lock;
    if (waste_kernel_thread_cancel_wait_v1(0) < 0) __builtin_trap();
    registry_enter();
    if (waiter->tid == pthread_self() && waiter->lock == lock) {
        uint32_t state = __atomic_load_n(&waiter->state, __ATOMIC_ACQUIRE);
        if (state == RW_WAITING) {
            unlink_waiter(lock, waiter);
        } else if (state == RW_GRANTED) {
            if (waiter->reader) {
                if (!waiter->holder || !owners[waiter->holder - 1].depth || !lock->_readers)
                    __builtin_trap();
                lock->_readers--;
                owners[waiter->holder - 1] = (read_owner){0};
            } else {
                if (lock->_writer != waiter->tid) __builtin_trap();
                lock->_writer = 0;
            }
        }
        if (waiter->holder && !owners[waiter->holder - 1].depth)
            owners[waiter->holder - 1] = (read_owner){0};
        grant_waiters(lock);
        __atomic_sub_fetch(&lock->_waiting, 1, __ATOMIC_RELEASE);
        *waiter = (rw_waiter){0};
    } else if (context->acquired) {
        pthread_t self = pthread_self();
        if (context->reader) {
            unsigned holder = context->holder;
            if (!holder || owners[holder - 1].tid != self ||
                owners[holder - 1].depth != 1 || !lock->_readers)
                __builtin_trap();
            lock->_readers--;
            owners[holder - 1] = (read_owner){0};
        } else {
            if (lock->_writer != self) __builtin_trap();
            lock->_writer = 0;
        }
        context->acquired = 0;
        grant_waiters(lock);
    }
    registry_leave();
}
int pthread_rwlock_destroy(pthread_rwlock_t *lock) {
    if(!valid(lock))return EINVAL;
    registry_enter();
    int status=lock->_state ? EINVAL : (lock->_writer || lock->_readers || lock->_waiting) ? EBUSY : 0;
    if(!status)lock->_state=RWLOCK_DEAD;
    registry_leave();return status;
}
static int lock_rw(pthread_rwlock_t *lock,int reader,int try_only,const struct timespec *timeout) {
    if(!valid(lock))return EINVAL;
    registry_enter();
    if(lock->_state){registry_leave();return EINVAL;}
    pthread_t self=pthread_self();
    unsigned holder=find_owner(lock,self);
    if(lock->_writer==self || (!reader && holder)){
        registry_leave();return try_only ? EBUSY : EDEADLK;
    }
    /* Recursive reads cannot wait behind a writer which needs this owner to
     * release its original read. New readers must respect the FIFO queue. */
    if(reader && holder){
        if(!owners[holder-1].depth){registry_leave();return EDEADLK;}
        if(lock->_readers==UINT32_MAX || owners[holder-1].depth==UINT32_MAX){registry_leave();return EAGAIN;}
        owners[holder-1].depth++;lock->_readers++;registry_leave();return 0;
    }
    if(!lock->_writer && !lock->_head && (reader || !lock->_readers)){
        if(reader){
            if(lock->_readers==UINT32_MAX || !(holder=reserve_owner(lock,self))){registry_leave();return EAGAIN;}
            owners[holder-1].depth=1;lock->_readers++;
        }else lock->_writer=self;
        registry_leave();return 0;
    }
    if(try_only){registry_leave();return EBUSY;}
    uint64_t deadline=0;
    if(timeout){
        if(timeout->tv_nsec<0 || timeout->tv_nsec>=1000000000){registry_leave();return EINVAL;}
        if(timeout->tv_sec>0 && (uint64_t)timeout->tv_sec>(UINT64_MAX-(uint64_t)timeout->tv_nsec)/1000000000){registry_leave();return EOVERFLOW;}
        if(timeout->tv_sec>=0)deadline=(uint64_t)timeout->tv_sec*1000000000+(uint64_t)timeout->tv_nsec;
    }
    unsigned index=WASTE_THREAD_MAX;
    for(unsigned i=0;i<WASTE_THREAD_MAX;i++){
        if(waiters[i].tid==self){registry_leave();return EDEADLK;}
        if(!waiters[i].tid)index=i;
    }
    if(index==WASTE_THREAD_MAX){registry_leave();return EAGAIN;}
    if(reader && !(holder=reserve_owner(lock,self))){registry_leave();return EAGAIN;}
    rw_waiter *waiter=&waiters[index];
    *waiter=(rw_waiter){self,lock,lock->_tail,0,RW_WAITING,(uint32_t)reader,holder};
    if(lock->_tail)waiters[lock->_tail-1].next=index+1;
    else lock->_head=index+1;
    lock->_tail=index+1;__atomic_add_fetch(&lock->_waiting,1,__ATOMIC_RELEASE);
    registry_leave();
    /* RWLOCK_PARK_BOUNDARY: the process-resident record and read reservation
     * are published before compare/enqueue. An early grant must be durable. */
    int status=0;
    rw_cancel_context cancel_context = {index, holder, (unsigned)reader, 0, lock};
    pthread_cleanup_push(cancel_rw_wait, &cancel_context);
    WASTE_CANCEL_POINT_BEGIN();
    for(;;){
        if(__atomic_load_n(&waiter->state,__ATOMIC_ACQUIRE)!=RW_WAITING)break;
        int waited=waste_wait_word(&waiter->state,RW_WAITING,
            timeout ? WASTE_WAIT_CLOCK_REALTIME : WASTE_WAIT_CLOCK_NONE,deadline);
        if(waited && waited!=-EAGAIN && waited!=-EINTR){status=-waited;break;}
    }
    waste_cancel_wait_set(0);
    /* RWLOCK_COMPLETION_BOUNDARY: a raw timeout has not yet won against grant. */
    registry_enter();
    uint32_t state=__atomic_load_n(&waiter->state,__ATOMIC_ACQUIRE);
    if(state==RW_WAITING){unlink_waiter(lock,waiter);grant_waiters(lock);}
    else status=(int)(state-RW_GRANTED);
    cancel_context.acquired = !status && state == RW_GRANTED;
    if(status && holder)owners[holder-1]=(read_owner){0};
    __atomic_sub_fetch(&lock->_waiting,1,__ATOMIC_RELEASE);
    *waiter=(rw_waiter){0};
    registry_leave();
    pthread_testcancel();
    pthread_cleanup_pop(0);
    /* RWLOCK_RETURN_BOUNDARY: no further object or waiter access is allowed. */
    return status;
}
int pthread_rwlock_rdlock(pthread_rwlock_t *lock){return lock_rw(lock,1,0,NULL);}
int pthread_rwlock_wrlock(pthread_rwlock_t *lock){return lock_rw(lock,0,0,NULL);}
int pthread_rwlock_tryrdlock(pthread_rwlock_t *lock){return lock_rw(lock,1,1,NULL);}
int pthread_rwlock_trywrlock(pthread_rwlock_t *lock){return lock_rw(lock,0,1,NULL);}
int pthread_rwlock_timedrdlock(pthread_rwlock_t *lock,const struct timespec *timeout){
    return timeout ? lock_rw(lock,1,0,timeout) : EINVAL;
}
int pthread_rwlock_timedwrlock(pthread_rwlock_t *lock,const struct timespec *timeout){
    return timeout ? lock_rw(lock,0,0,timeout) : EINVAL;
}
int pthread_rwlock_unlock(pthread_rwlock_t *lock) {
    if(!valid(lock))return EINVAL;
    registry_enter();
    if(lock->_state){registry_leave();return EINVAL;}
    pthread_t self=pthread_self();
    if(lock->_writer==self)lock->_writer=0;
    else {
        unsigned holder=find_owner(lock,self);
        if(!holder || !owners[holder-1].depth){registry_leave();return EPERM;}
        lock->_readers--;
        if(!--owners[holder-1].depth)owners[holder-1]=(read_owner){0};
    }
    grant_waiters(lock);
    registry_leave();return 0;
}
#endif
