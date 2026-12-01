#ifndef JAVA_CONDITION_PROBE_H
#define JAVA_CONDITION_PROBE_H
#include <pthread.h>
#include <stdint.h>
#include <unistd.h>
#include <errno.h>
struct condition_probe {
    pthread_mutex_t mutex;
    pthread_cond_t condition,ack;
    unsigned ready,pulse,start,turn,counter,complement,rows[4][8];
};
struct condition_argument {struct condition_probe *probe;unsigned index;};
static void condition_deadline(clockid_t clock,struct timespec *value,long nanoseconds){
    clock_gettime(clock,value);value->tv_nsec+=nanoseconds;
    if(value->tv_nsec>=1000000000){value->tv_sec+=value->tv_nsec/1000000000;value->tv_nsec%=1000000000;}
}
static void *condition_worker(void *pointer){
    struct condition_argument *arg=(struct condition_argument *)pointer;
    struct condition_probe *probe=arg->probe;unsigned id=arg->index,*row=probe->rows[id];
    errno=80+id;pthread_mutex_lock(&probe->mutex);
    __atomic_add_fetch(&probe->ready,1,__ATOMIC_RELEASE);
    while(!probe->start){
        int status=pthread_cond_wait(&probe->condition,&probe->mutex);
        if(status){row[0]=status;break;}
        if(!probe->start){probe->pulse++;pthread_cond_signal(&probe->ack);}
    }
    pthread_mutex_unlock(&probe->mutex);
    for(unsigned round=0;round<16;round++){
        pthread_mutex_lock(&probe->mutex);
        while(probe->turn!=id){
            struct timespec deadline;condition_deadline(CLOCK_MONOTONIC,&deadline,0);deadline.tv_sec+=10;
            int status=pthread_cond_timedwait(&probe->condition,&probe->mutex,&deadline);
            if(status){row[1]=status;break;}
        }
        row[3]+=probe->complement==~probe->counter;
        unsigned before=probe->counter;usleep(1000);
        row[2]+=probe->counter==before;
        probe->counter++;probe->complement=~probe->counter;probe->turn=(id+1)%4;
        row[4]+=pthread_cond_broadcast(&probe->condition)==0;
        if(pthread_mutex_unlock(&probe->mutex))row[7]++;
    }
    row[5]=errno;return(void *)(uintptr_t)(1000+id);
}
#endif
