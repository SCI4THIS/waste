/* Public lock observations and private ABI limits; expectations live in WAST. */
#include "pthread-rwlock.h"
#include <dlfcn.h>
#include <string.h>
#include <sys/wait.h>
static uint32_t observations[512];static unsigned used;
static void emit(unsigned value){observations[used++]=value;}
static rw_probe fifo,batch;
static rw_probe canceled;
static pthread_rwlock_t many[1025];
static void prepare(rw_probe *probe){
    probe->complement=~0u;
    emit(sem_init(&probe->ready,0,0));
    for(unsigned i=0;i<4;i++)emit(sem_init(&probe->release[i],0,0));
}
static void dispose(rw_probe *probe){
    emit(sem_destroy(&probe->ready));
    for(unsigned i=0;i<4;i++)emit(sem_destroy(&probe->release[i]));
    emit(pthread_rwlock_destroy(&probe->lock));
}
static void queued(rw_probe *probe,unsigned count){
    while(__atomic_load_n(&probe->lock._waiting,__ATOMIC_ACQUIRE)!=count)usleep(1000);
}
static void report(rw_probe *probe,unsigned id){
    emit(probe->order[id]);
    for(unsigned i=0;i<8;i++)emit(probe->rows[id][i]);
}
int main(void){
    pthread_rwlock_t lock=PTHREAD_RWLOCK_INITIALIZER;
    pthread_rwlockattr_t attr=0;int shared=-1;
    struct timespec invalid={0,1000000000};
    emit(sizeof(lock));emit(_Alignof(pthread_rwlock_t));
    emit(pthread_rwlockattr_init(NULL));emit(pthread_rwlockattr_destroy(&attr));
    emit(pthread_rwlockattr_init(&attr));emit(pthread_rwlockattr_getpshared(&attr,&shared));emit(shared);
    emit(pthread_rwlockattr_setpshared(&attr,PTHREAD_PROCESS_SHARED));
    emit(pthread_rwlockattr_setpshared(&attr,5));emit(pthread_rwlockattr_setpshared(&attr,PTHREAD_PROCESS_PRIVATE));
    emit(pthread_rwlockattr_getpshared(&attr,NULL));emit(pthread_rwlock_init(NULL,&attr));
    emit(pthread_rwlock_init(&lock,&attr));emit(pthread_rwlockattr_destroy(&attr));emit(pthread_rwlock_init(&lock,&attr));
    errno=73;emit(pthread_rwlock_rdlock(&lock));emit(pthread_rwlock_rdlock(&lock));emit(lock._readers);
    emit(pthread_rwlock_trywrlock(&lock));emit(pthread_rwlock_wrlock(&lock));emit(pthread_rwlock_destroy(&lock));
    emit(pthread_rwlock_unlock(&lock));emit(lock._readers);emit(pthread_rwlock_unlock(&lock));emit(pthread_rwlock_unlock(&lock));
    emit(pthread_rwlock_wrlock(&lock));emit(pthread_rwlock_tryrdlock(&lock));emit(pthread_rwlock_trywrlock(&lock));
    emit(pthread_rwlock_rdlock(&lock));emit(pthread_rwlock_wrlock(&lock));emit(pthread_rwlock_unlock(&lock));
    emit(pthread_rwlock_timedrdlock(&lock,&invalid));emit(pthread_rwlock_unlock(&lock));
    emit(pthread_rwlock_timedwrlock(&lock,&invalid));emit(pthread_rwlock_unlock(&lock));emit(errno);
    emit(pthread_rwlock_timedrdlock(&lock,NULL));emit(pthread_rwlock_timedwrlock(&lock,NULL));
    emit(pthread_rwlock_destroy(&lock));emit(pthread_rwlock_rdlock(&lock));emit(pthread_rwlock_destroy(&lock));
    emit(pthread_rwlock_init(&lock,NULL));emit(pthread_rwlock_destroy(&lock));
    void *library=dlopen("/tmp/java-rwlock.so.wasm",RTLD_NOW);
    void *(*foreign)(void *)=library?(void *(*)(void *))dlsym(library,"java_rwlock_worker"):NULL;
    emit(library!=NULL);emit(foreign!=NULL);if(!foreign)return 2;
    prepare(&fifo);emit(pthread_rwlock_rdlock(&fifo.lock));
    pthread_t threads[4]={0};rw_argument args[4];
    for(unsigned i=0;i<4;i++){
        args[i]=(rw_argument){&fifo,i,i&1,0};
        emit(pthread_create(&threads[i],NULL,i&1?foreign:rw_worker,&args[i]));queued(&fifo,i+1);
    }
    emit(pthread_rwlock_rdlock(&fifo.lock));emit(fifo.lock._readers);emit(pthread_rwlock_unlock(&fifo.lock));
    emit(pthread_rwlock_destroy(&fifo.lock));emit(pthread_rwlock_unlock(&fifo.lock));
    for(unsigned i=0;i<4;i++){
        emit(sem_wait(&fifo.ready));emit(fifo.order[i]);
        emit(pthread_rwlock_destroy(&fifo.lock));emit(sem_post(&fifo.release[i]));
        void *result=NULL;emit(pthread_join(threads[i],&result));emit((uintptr_t)result);report(&fifo,i);
    }
    emit(fifo.value);emit(fifo.complement==~fifo.value);dispose(&fifo);
    prepare(&batch);emit(pthread_rwlock_wrlock(&batch.lock));
    for(unsigned i=0;i<3;i++){
        args[i]=(rw_argument){&batch,i,i<2,0};
        emit(pthread_create(&threads[i],NULL,i==1?foreign:rw_worker,&args[i]));queued(&batch,i+1);
    }
    emit(pthread_rwlock_unlock(&batch.lock));emit(sem_wait(&batch.ready));emit(sem_wait(&batch.ready));
    emit(batch.lock._readers);emit(batch.order[0]+batch.order[1]);emit(batch.order[2]);
    emit(sem_post(&batch.release[0]));void *result=NULL;emit(pthread_join(threads[0],&result));emit((uintptr_t)result);
    emit(batch.order[2]);emit(sem_post(&batch.release[1]));emit(pthread_join(threads[1],&result));emit((uintptr_t)result);
    emit(sem_wait(&batch.ready));emit(batch.order[2]);emit(sem_post(&batch.release[2]));
    emit(pthread_join(threads[2],&result));emit((uintptr_t)result);emit(batch.value);
    /* Error returns do not change errno, and a real timeout retires its queue. */
    emit(pthread_rwlock_wrlock(&batch.lock));args[0]=(rw_argument){&batch,0,0,1};
    emit(pthread_create(&threads[0],NULL,foreign,&args[0]));emit(pthread_join(threads[0],&result));emit((uintptr_t)result);
    for(unsigned i=0;i<8;i++)emit(batch.rows[0][i]);
    emit(batch.lock._waiting);emit(pthread_rwlock_unlock(&batch.lock));dispose(&batch);
    /* Deferred cancellation removes a blocked writer without changing the
     * caller's held read lock, then permits the next writer to acquire. */
    canceled.rows[0][0]=0;emit(pthread_rwlock_init(&canceled.lock,NULL));
    emit(pthread_rwlock_rdlock(&canceled.lock));
    args[0]=(rw_argument){&canceled,0,0,2};
    emit(pthread_create(&threads[0],NULL,rw_worker,&args[0]));queued(&canceled,1);
    emit(pthread_cancel(threads[0]));emit(pthread_join(threads[0],&result));
    emit((uintptr_t)result==(uintptr_t)PTHREAD_CANCELED);emit(canceled.rows[0][0]);
    emit(canceled.lock._waiting);emit(canceled.lock._readers);
    emit(pthread_rwlock_unlock(&canceled.lock));
    emit(pthread_rwlock_trywrlock(&canceled.lock));emit(pthread_rwlock_unlock(&canceled.lock));
    emit(pthread_rwlock_destroy(&canceled.lock));
    /* Reader cancellation against a held writer must likewise retire its
     * reserved owner slot and leave the lock immediately destroyable. */
    canceled.rows[0][0]=0;emit(pthread_rwlock_init(&canceled.lock,NULL));
    emit(pthread_rwlock_wrlock(&canceled.lock));
    args[0]=(rw_argument){&canceled,0,1,3};
    emit(pthread_create(&threads[0],NULL,rw_worker,&args[0]));queued(&canceled,1);
    emit(pthread_cancel(threads[0]));emit(pthread_join(threads[0],&result));
    emit((uintptr_t)result==(uintptr_t)PTHREAD_CANCELED);emit(canceled.rows[0][0]);
    emit(canceled.lock._waiting);emit(canceled.lock._readers);
    emit(pthread_rwlock_unlock(&canceled.lock));
    emit(pthread_rwlock_tryrdlock(&canceled.lock));emit(pthread_rwlock_unlock(&canceled.lock));
    emit(pthread_rwlock_destroy(&canceled.lock));
    /* Fork retires vanished wait operations, retaining existing ownership. */
    prepare(&fifo);emit(pthread_rwlock_init(&fifo.lock,NULL));emit(pthread_rwlock_rdlock(&fifo.lock));
    emit(pthread_rwlock_rdlock(&fifo.lock));
    for(unsigned i=0;i<2;i++){
        args[i]=(rw_argument){&fifo,i,i,0};emit(pthread_create(&threads[i],NULL,rw_worker,&args[i]));queued(&fifo,i+1);
    }
    int descriptors[2];emit(pipe(descriptors));pid_t child=fork();
    if(!child){
        uint32_t report[7];
        report[0]=pthread_rwlock_destroy(&fifo.lock);report[1]=fifo.lock._waiting;report[2]=fifo.lock._readers;
        report[3]=pthread_rwlock_unlock(&fifo.lock);report[4]=pthread_rwlock_unlock(&fifo.lock);
        report[5]=pthread_rwlock_trywrlock(&fifo.lock);report[6]=pthread_rwlock_unlock(&fifo.lock);
        _exit(write(descriptors[1],report,sizeof(report))==sizeof(report)?0:3);
    }
    int status=-1;emit(child>0 && waitpid(child,&status,0)==child && status==0);
    uint32_t forked[7]={0};emit(read(descriptors[0],forked,sizeof(forked))==sizeof(forked));
    for(unsigned i=0;i<7;i++)emit(forked[i]);
    emit(fifo.lock._waiting);emit(fifo.lock._readers);
    emit(pthread_rwlock_unlock(&fifo.lock));emit(pthread_rwlock_unlock(&fifo.lock));
    for(unsigned i=0;i<2;i++){
        emit(sem_wait(&fifo.ready));emit(sem_post(&fifo.release[i]));emit(pthread_join(threads[i],&result));emit((uintptr_t)result);
    }
    emit(close(descriptors[0]));emit(close(descriptors[1]));dispose(&fifo);
    /* The child must retain the caller's copied writer ownership as well. */
    pthread_rwlock_t writer=PTHREAD_RWLOCK_INITIALIZER;emit(pthread_rwlock_wrlock(&writer));
    emit(pipe(descriptors));child=fork();
    if(!child){
        uint32_t report[5];
        report[0]=pthread_rwlock_trywrlock(&writer);report[1]=pthread_rwlock_unlock(&writer);
        report[2]=pthread_rwlock_trywrlock(&writer);report[3]=pthread_rwlock_unlock(&writer);
        report[4]=pthread_rwlock_destroy(&writer);
        _exit(write(descriptors[1],report,sizeof(report))==sizeof(report)?0:3);
    }
    status=-1;emit(child>0 && waitpid(child,&status,0)==child && status==0);
    uint32_t writer_forked[5]={0};emit(read(descriptors[0],writer_forked,sizeof(writer_forked))==sizeof(writer_forked));
    for(unsigned i=0;i<5;i++)emit(writer_forked[i]);
    emit(pthread_rwlock_tryrdlock(&writer));emit(pthread_rwlock_unlock(&writer));
    emit(pthread_rwlock_tryrdlock(&writer));emit(pthread_rwlock_unlock(&writer));emit(pthread_rwlock_destroy(&writer));
    emit(close(descriptors[0]));emit(close(descriptors[1]));
    /* Distinct reader ownership is bounded; write ownership needs no slot. */
    unsigned acquired=0,errors=0;
    for(unsigned i=0;i<1024;i++){int code=pthread_rwlock_rdlock(&many[i]);if(code)errors++;else acquired++;}
    emit(acquired);emit(errors);emit(pthread_rwlock_rdlock(&many[1024]));
    emit(pthread_rwlock_trywrlock(&many[1024]));emit(pthread_rwlock_unlock(&many[1024]));
    for(unsigned i=0;i<1024;i++)errors+=pthread_rwlock_unlock(&many[i])!=0;
    emit(errors);emit(pthread_rwlock_rdlock(&many[1024]));
    many[1024]._readers=UINT32_MAX;emit(pthread_rwlock_rdlock(&many[1024]));many[1024]._readers=1;
    emit(pthread_rwlock_unlock(&many[1024]));emit(pthread_rwlock_destroy(&many[1024]));
    emit(dlclose(library));
    return write(1,observations,used*sizeof(*observations))==(ssize_t)(used*sizeof(*observations))?0:1;
}
