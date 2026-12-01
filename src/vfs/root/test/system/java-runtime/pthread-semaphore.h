#ifndef JAVA_SEMAPHORE_PROBE_H
#define JAVA_SEMAPHORE_PROBE_H
#include <pthread.h>
#include <semaphore.h>
#include <stdint.h>
#include <unistd.h>
#include <errno.h>
struct semaphore_probe {
    sem_t turn[4],ready,release;
    unsigned counter,complement,rows[4][7];
};
struct semaphore_argument {struct semaphore_probe *probe;unsigned index;};
static void *semaphore_worker(void *pointer){
    struct semaphore_argument *arg=(struct semaphore_argument *)pointer;
    struct semaphore_probe *probe=arg->probe;unsigned id=arg->index,*row=probe->rows[id];
    errno=80+id;
    if(sem_post(&probe->ready))row[0]++;
    if(sem_wait(&probe->release))row[0]++;
    for(unsigned round=0;round<16;round++){
        if(sem_wait(&probe->turn[id])){row[0]++;break;}
        row[6]++;
        row[1]+=probe->complement==~probe->counter;
        unsigned before=probe->counter;usleep(1000);
        row[2]+=probe->counter==before;
        probe->counter++;probe->complement=~probe->counter;
        row[3]+=sem_post(&probe->turn[(id+1)%4])==0;
    }
    row[4]=errno;return(void *)(uintptr_t)(1000+id);
}
#endif
