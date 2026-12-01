/* Shared-v1 unnamed process-private semaphores. No allocation or mutex is
 * needed, including when posting from a signal handler. Slow waiters retain
 * a reference until their final combined token/reference update. */
#ifdef WASTE_SHARED_MEMORY_V1
#include <semaphore.h>
#include <errno.h>
#include <waste/wait.h>
#include <pthread.h>
#include <unistd.h>
#include "include/mutation.h"
#include "include/cancellation.h"

#define SEM_DEAD UINT32_C(0x80000000)
#define SEM_REFERENCE (UINT64_C(1) << 32)
_Static_assert(sizeof(sem_t)==32 && _Alignof(sem_t)==8,"shared-v1 semaphore ABI");

static int failed(int error) { errno=error;return -1; }
static int valid(const sem_t *sem) {
    return sem && !((uintptr_t)sem & 7u);
}
/* A fork child inherits semaphore tokens but none of the peer threads which
 * contributed waiter references. Repair those process-private references on
 * first child use; the semaphore object's token count remains a copied value. */
static void repair_after_fork(sem_t *sem) {
    uint32_t pid = (uint32_t)getpid();
    if (__atomic_load_n(&sem->_reserved[0], __ATOMIC_ACQUIRE) == pid) return;
    if (waste_kernel_mutation_enter_v1()) __builtin_trap();
    if (__atomic_load_n(&sem->_reserved[0], __ATOMIC_RELAXED) != pid) {
        uint64_t state = __atomic_load_n(&sem->_state, __ATOMIC_RELAXED);
        __atomic_store_n(&sem->_state, (uint32_t)state, __ATOMIC_RELEASE);
        __atomic_store_n(&sem->_reserved[0], pid, __ATOMIC_RELEASE);
    }
    if (waste_kernel_mutation_leave_v1()) __builtin_trap();
}
static volatile uint32_t *token_word(sem_t *sem) {
    /* The guest ABI and Wasm memory are little endian. */
    return (volatile uint32_t *)&sem->_state;
}
int sem_init(sem_t *sem,int shared,unsigned int value) {
    if(!valid(sem) || value>SEM_VALUE_MAX)return failed(EINVAL);
    if(shared)return failed(ENOTSUP);
    if(waste_kernel_mutation_enter_v1())__builtin_trap();
    for(unsigned i=0;i<3;i++)sem->_reserved[i]=0;
    __atomic_store_n(&sem->_reserved[0],(uint32_t)getpid(),__ATOMIC_RELEASE);
    __atomic_store_n(&sem->_state,value,__ATOMIC_RELEASE);
    if(waste_kernel_mutation_leave_v1())__builtin_trap();
    return 0;
}
int sem_destroy(sem_t *sem) {
    if(!valid(sem))return failed(EINVAL);
    repair_after_fork(sem);
    uint64_t state=__atomic_load_n(&sem->_state,__ATOMIC_RELAXED);
    for(;;){
        if((uint32_t)state & SEM_DEAD)return failed(EINVAL);
        if(state>>32)return failed(EBUSY);
        if(__atomic_compare_exchange_n(&sem->_state,&state,SEM_DEAD,0,
                                      __ATOMIC_RELEASE,__ATOMIC_RELAXED))return 0;
    }
}
int sem_getvalue(sem_t *sem,int *value) {
    if(!valid(sem)||!value)return failed(EINVAL);
    repair_after_fork(sem);
    uint32_t tokens=(uint32_t)__atomic_load_n(&sem->_state,__ATOMIC_RELAXED);
    if(tokens & SEM_DEAD)return failed(EINVAL);
    *value=(int)tokens;return 0;
}
int sem_post(sem_t *sem) {
    if(!valid(sem))return failed(EINVAL);
    repair_after_fork(sem);
    if(waste_kernel_mutation_enter_v1())__builtin_trap();
    uint64_t state=__atomic_load_n(&sem->_state,__ATOMIC_RELAXED);
    int error=0;
    for(;;){
        if((uint32_t)state & SEM_DEAD){error=EINVAL;break;}
        if((uint32_t)state==SEM_VALUE_MAX){error=EOVERFLOW;break;}
        if(__atomic_compare_exchange_n(&sem->_state,&state,state+1,0,
                                      __ATOMIC_RELEASE,__ATOMIC_RELAXED)){
            /* Keep the selected process's peers/handlers deferred through
             * wake: the last consumer could otherwise free the object before
             * wake validates its borrowed address. Use the captured waiter
             * count, never read the object again after publishing the token. */
            if((state>>32) && waste_wake_word(token_word(sem),1)<0)__builtin_trap();
            break;
        }
    }
    if(waste_kernel_mutation_leave_v1())__builtin_trap();
    /* SEM_POST_RETURN_BOUNDARY: no further object access is permitted. */
    return error ? failed(error) : 0;
}
/* Returns 0 on consumption, EAGAIN on an empty object, or EINVAL. */
static int consume(sem_t *sem) {
    if(!valid(sem))return EINVAL;
    repair_after_fork(sem);
    uint64_t state=__atomic_load_n(&sem->_state,__ATOMIC_RELAXED);
    for(;;){
        if((uint32_t)state & SEM_DEAD)return EINVAL;
        if(!(uint32_t)state)return EAGAIN;
        if(__atomic_compare_exchange_n(&sem->_state,&state,state-1,0,
                                      __ATOMIC_ACQUIRE,__ATOMIC_RELAXED))return 0;
    }
}
int sem_trywait(sem_t *sem) {
    int error=consume(sem);return error ? failed(error) : 0;
}
static int wait_semaphore(sem_t *sem,const struct timespec *timeout,int timed) {
    pthread_testcancel();
    if(!valid(sem))return failed(EINVAL);
    repair_after_fork(sem);
    int error=consume(sem);
    if(error!=EAGAIN){
        /* SEM_WAIT_FAST_COMMITTED_BOUNDARY: success transferred a token.
         * A later cancellation belongs to the caller's next point. */
        return error ? failed(error) : 0;
    }
    uint64_t deadline=0;
    if(timed){
        if(!timeout || timeout->tv_nsec<0 || timeout->tv_nsec>=1000000000)return failed(EINVAL);
        if(timeout->tv_sec>0 && (uint64_t)timeout->tv_sec>(UINT64_MAX-(uint64_t)timeout->tv_nsec)/1000000000)
            return failed(EOVERFLOW);
        if(timeout->tv_sec>=0)deadline=(uint64_t)timeout->tv_sec*1000000000+(uint64_t)timeout->tv_nsec;
    }
    if(waste_kernel_mutation_enter_v1())__builtin_trap();
    uint64_t state=__atomic_load_n(&sem->_state,__ATOMIC_RELAXED);
    for(;;){
        if((uint32_t)state & SEM_DEAD){
            if(waste_kernel_mutation_leave_v1())__builtin_trap();
            return failed(EINVAL);
        }
        if((state>>32)==UINT32_MAX){
            if(waste_kernel_mutation_leave_v1())__builtin_trap();
            return failed(EAGAIN);
        }
        if(__atomic_compare_exchange_n(&sem->_state,&state,state+SEM_REFERENCE,0,
                                      __ATOMIC_RELAXED,__ATOMIC_RELAXED))break;
    }
    if(waste_kernel_mutation_leave_v1())__builtin_trap();
    /* SEM_WAIT_REGISTERED_BOUNDARY: publication precedes kernel enrollment.
     * A post here must be retained even if wake finds no kernel waiter. */
    for(;;){
        state=__atomic_load_n(&sem->_state,__ATOMIC_RELAXED);
        if((uint32_t)state){
            if(waste_kernel_mutation_enter_v1())__builtin_trap();
            state=__atomic_load_n(&sem->_state,__ATOMIC_RELAXED);
            if(!(uint32_t)state){
                if(waste_kernel_mutation_leave_v1())__builtin_trap();
                continue;
            }
            if(__atomic_compare_exchange_n(&sem->_state,&state,state-SEM_REFERENCE-1,0,
                                          __ATOMIC_ACQUIRE,__ATOMIC_RELAXED)){
                if(waste_kernel_mutation_leave_v1())__builtin_trap();
                /* SEM_WAIT_SLOW_COMMITTED_BOUNDARY: the final update has
                 * transferred the token and released the waiter reference. */
                return 0;
            }
            if(waste_kernel_mutation_leave_v1())__builtin_trap();
            continue;
        }
        waste_cancel_wait_set(1);
        int status=waste_wait_word(token_word(sem),0,
            timed ? WASTE_WAIT_CLOCK_REALTIME : WASTE_WAIT_CLOCK_NONE,deadline);
        waste_cancel_wait_set(0);
        if(!status || status==-EAGAIN)continue;
        /* The final reference update is the last access to the object, on
         * interruption and timeout too. A caught handler has already run. */
        if(waste_kernel_mutation_enter_v1())__builtin_trap();
        __atomic_fetch_sub(&sem->_state,SEM_REFERENCE,__ATOMIC_RELEASE);
        if(waste_kernel_mutation_leave_v1())__builtin_trap();
        if(-status==ECANCELED)pthread_testcancel();
        return failed(-status);
    }
}
int sem_wait(sem_t *sem){return wait_semaphore(sem,NULL,0);}
int sem_timedwait(sem_t *sem,const struct timespec *timeout){return wait_semaphore(sem,timeout,1);}
#endif
