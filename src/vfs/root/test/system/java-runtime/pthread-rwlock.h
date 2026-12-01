#ifndef JAVA_RWLOCK_PROBE_H
#define JAVA_RWLOCK_PROBE_H
#include <pthread.h>
#include <semaphore.h>
#include <errno.h>
#include <stdint.h>
#include <unistd.h>
typedef struct {
    pthread_rwlock_t lock;
    sem_t ready, release[4];
    unsigned sequence, value, complement, order[4], rows[4][8];
} rw_probe;
typedef struct { rw_probe *probe; unsigned id, reader, mode; } rw_argument;
static void rw_cancel_seen(void *pointer) {
    rw_argument *arg=(rw_argument *)pointer;
    __atomic_store_n(&arg->probe->rows[arg->id][0],1,__ATOMIC_RELEASE);
}
static void *rw_worker(void *pointer) {
    rw_argument *arg=(rw_argument *)pointer;
    rw_probe *probe=arg->probe;unsigned id=arg->id,*row=probe->rows[id];
    errno=80+id;
    if(arg->mode==1){
        struct timespec expired={-1,0}, invalid={0,1000000000},huge={INT64_MAX,0},deadline;
        row[0]=pthread_rwlock_tryrdlock(&probe->lock);
        row[1]=pthread_rwlock_trywrlock(&probe->lock);
        row[2]=pthread_rwlock_timedrdlock(&probe->lock,&expired);
        row[3]=pthread_rwlock_timedwrlock(&probe->lock,&invalid);
        row[4]=pthread_rwlock_timedwrlock(&probe->lock,&huge);
        row[5]=pthread_rwlock_unlock(&probe->lock);
        clock_gettime(CLOCK_REALTIME,&deadline);deadline.tv_nsec+=2000000;
        if(deadline.tv_nsec>=1000000000){deadline.tv_nsec-=1000000000;deadline.tv_sec++;}
        row[6]=pthread_rwlock_timedwrlock(&probe->lock,&deadline);
        row[7]=errno;
        return (void *)1;
    }
    if(arg->mode==2 || arg->mode==3){
        pthread_cleanup_push(rw_cancel_seen,arg);
        row[1]=arg->mode==2 ? pthread_rwlock_wrlock(&probe->lock) :
                              pthread_rwlock_rdlock(&probe->lock);
        pthread_cleanup_pop(0);
        return (void *)1;
    }
    row[0]=arg->reader ? pthread_rwlock_rdlock(&probe->lock) : pthread_rwlock_wrlock(&probe->lock);
    if(row[0])return (void *)2;
    probe->order[id]=__atomic_add_fetch(&probe->sequence,1,__ATOMIC_RELAXED);
    row[1]=probe->complement==~probe->value;
    row[2]=probe->value;
    if(!arg->reader){
        unsigned before=probe->value;
        usleep(1000);row[3]=probe->value==before;
        probe->value=before+1;probe->complement=~probe->value;
    }
    row[4]=sem_post(&probe->ready);
    row[5]=sem_wait(&probe->release[id]);
    row[6]=pthread_rwlock_unlock(&probe->lock);row[7]=errno;
    return (void *)1;
}
#endif
