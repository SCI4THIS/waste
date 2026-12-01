/* Compiled C/C++ semaphore observations; expected values live in WAST. */
#include "pthread-semaphore.h"
#include <dlfcn.h>
#include <string.h>
#include <signal.h>

static int32_t observations[256];static unsigned used;
static void emit(int32_t value){observations[used++]=value;}
static void failure(int value){emit(value);emit(errno);}
static struct semaphore_probe context;
static sem_t signal_sem;
static volatile sig_atomic_t caught,handler_result,handler_errno;
static void post_signal(int signal){
    (void)signal;int saved=errno;
    handler_result=sem_post(&signal_sem);handler_errno=errno;caught++;
    errno=saved;
}
int main(void){
    sem_t sem,full,before;int value=-123;
    struct timespec invalid={0,1000000000},negative={0,-1},expired={-1,0},huge={INT64_MAX,0};
    emit(sizeof(sem_t));emit(_Alignof(sem_t));emit(SEM_VALUE_MAX);
    errno=73;emit(sysconf(_SC_SEM_VALUE_MAX));emit(sysconf(_SC_SEM_NSEMS_MAX));emit(errno);
    failure(sem_init(NULL,0,0));
    memset(&sem,0x5a,sizeof(sem));before=sem;
    failure(sem_init(&sem,1,0));emit(!memcmp(&sem,&before,sizeof(sem)));
    failure(sem_init(&sem,0,(unsigned)SEM_VALUE_MAX+1));emit(!memcmp(&sem,&before,sizeof(sem)));
    errno=74;emit(sem_init(&sem,0,2));emit(errno);emit(sem_getvalue(&sem,&value));emit(value);
    emit(sem_trywait(&sem));emit(sem_getvalue(&sem,&value));emit(value);
    emit(sem_wait(&sem));emit(sem_getvalue(&sem,&value));emit(value);emit(errno);
    failure(sem_trywait(&sem));failure(sem_timedwait(&sem,&invalid));failure(sem_timedwait(&sem,&negative));
    failure(sem_timedwait(&sem,NULL));failure(sem_timedwait(&sem,&huge));failure(sem_timedwait(&sem,&expired));
    struct timespec deadline,after;clock_gettime(CLOCK_REALTIME,&deadline);deadline.tv_nsec+=2000000;
    if(deadline.tv_nsec>=1000000000){deadline.tv_nsec-=1000000000;deadline.tv_sec++;}
    failure(sem_timedwait(&sem,&deadline));clock_gettime(CLOCK_REALTIME,&after);
    emit(after.tv_sec>deadline.tv_sec||(after.tv_sec==deadline.tv_sec&&after.tv_nsec>=deadline.tv_nsec));
    errno=75;emit(sem_post(&sem));emit(sem_timedwait(&sem,&expired));emit(errno);
    emit(sem_post(&sem));emit(sem_timedwait(&sem,&invalid));emit(errno);
    emit(sem_init(&full,0,SEM_VALUE_MAX));failure(sem_post(&full));
    emit(sem_getvalue(&full,&value));emit(value);emit(sem_trywait(&full));
    emit(sem_getvalue(&full,&value));emit(value);emit(sem_post(&full));emit(sem_destroy(&full));
    emit(sem_destroy(&sem));failure(sem_destroy(&sem));failure(sem_post(&sem));failure(sem_wait(&sem));
    failure(sem_trywait(&sem));failure(sem_timedwait(&sem,&expired));
    value=-123;failure(sem_getvalue(&sem,&value));emit(value);
    emit(sem_init(&sem,0,0));emit(sem_destroy(&sem));
    void *library=dlopen("/tmp/java-semaphore.so.wasm",RTLD_NOW);
    void *(*worker)(void *)=library?(void *(*)(void *))dlsym(library,"java_semaphore_worker"):NULL;
    emit(library!=NULL);emit(worker!=NULL);
    for(unsigned i=0;i<4;i++)emit(sem_init(&context.turn[i],0,i==0));
    emit(sem_init(&context.ready,0,0));emit(sem_init(&context.release,0,0));context.complement=~0u;
    pthread_t threads[4]={0};struct semaphore_argument arguments[4];unsigned created=0;
    for(unsigned i=0;i<4;i++){
        arguments[i]=(struct semaphore_argument){&context,i};
        int status=pthread_create(&threads[i],NULL,i<2?semaphore_worker:worker,&arguments[i]);emit(status);
        if(!status)created++;
    }
    if(created==4){
        for(unsigned i=0;i<4;i++)emit(sem_wait(&context.ready));
        /* Observe the frozen ABI's active registrations to force the busy
         * destruction case; do not infer blocking from an elapsed delay. */
        while((__atomic_load_n(&context.release._state,__ATOMIC_ACQUIRE)>>32)!=4)usleep(1000);
        failure(sem_destroy(&context.release));emit(sem_getvalue(&context.release,&value));emit(value);
        for(unsigned i=0;i<4;i++)emit(sem_post(&context.release));
        for(unsigned i=0;i<4;i++){
            void *result=NULL;emit(pthread_join(threads[i],&result));context.rows[i][5]=(unsigned)(uintptr_t)result;
            for(unsigned word=0;word<7;word++)emit(context.rows[i][word]);
        }
    }
    emit(context.counter);emit(context.complement==~context.counter);
    for(unsigned i=0;i<4;i++){emit(sem_getvalue(&context.turn[i],&value));emit(value);emit(sem_destroy(&context.turn[i]));}
    emit(sem_destroy(&context.ready));emit(sem_destroy(&context.release));emit(dlclose(library));
    emit(sem_init(&signal_sem,0,0));struct sigaction action={0};action.sa_handler=post_signal;action.sa_flags=SA_RESTART;
    emit(sigaction(SIGALRM,&action,NULL));emit(alarm(1));errno=76;
    failure(sem_wait(&signal_sem));emit(caught);emit(handler_result);emit(handler_errno);
    emit(sem_getvalue(&signal_sem,&value));emit(value);emit(sem_wait(&signal_sem));
    emit(sem_getvalue(&signal_sem,&value));emit(value);emit(sem_destroy(&signal_sem));
    return write(1,observations,used*sizeof(*observations))==(ssize_t)(used*sizeof(*observations))?0:1;
}
