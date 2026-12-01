/* Public condition observations; canonical WAST owns expectations. */
#include "pthread-condition.h"
#include <dlfcn.h>
static pthread_cond_t initial=PTHREAD_COND_INITIALIZER;
static struct condition_probe context;
static unsigned output[192],used;
static void emit(unsigned value){output[used++]=value;}
int main(void){
    pthread_condattr_t attr;clockid_t clock=-1;int shared=-1;
    pthread_mutex_t mutex=PTHREAD_MUTEX_INITIALIZER,other=PTHREAD_MUTEX_INITIALIZER;
    pthread_mutex_t clockwait_mutex=PTHREAD_MUTEX_INITIALIZER;
    pthread_cond_t condition;
    struct timespec expired={-1,0},invalid={0,1000000000},huge={INT64_MAX,0};
    errno=77;
    emit(sizeof(pthread_cond_t));emit(_Alignof(pthread_cond_t));emit(sizeof(pthread_condattr_t));
    emit(pthread_condattr_init(&attr));emit(pthread_condattr_getclock(&attr,&clock));emit(clock);
    emit(pthread_condattr_setclock(&attr,CLOCK_MONOTONIC));emit(pthread_condattr_getclock(&attr,&clock));emit(clock);
    emit(pthread_condattr_setclock(&attr,99));emit(pthread_condattr_getclock(&attr,&clock));emit(clock);
    emit(pthread_condattr_getpshared(&attr,&shared));emit(shared);
    emit(pthread_condattr_setpshared(&attr,PTHREAD_PROCESS_SHARED));emit(pthread_condattr_setpshared(&attr,2));
    emit(pthread_condattr_setpshared(&attr,PTHREAD_PROCESS_PRIVATE));
    emit(pthread_cond_signal(&initial));emit(pthread_cond_broadcast(&initial));emit(pthread_cond_destroy(&initial));
    emit(pthread_cond_signal(&initial));emit(pthread_cond_destroy(&initial));
    emit(pthread_mutex_lock(&mutex));emit(pthread_cond_wait(&initial,&mutex));emit(pthread_mutex_unlock(&mutex));
    emit(pthread_cond_init(&condition,&attr));emit(pthread_condattr_destroy(&attr));
    emit(pthread_condattr_getclock(&attr,&clock));emit(pthread_condattr_destroy(&attr));
    emit(pthread_cond_init(&initial,&attr));emit(pthread_cond_init(&initial,NULL));
    emit(pthread_cond_wait(&condition,&mutex));
    emit(pthread_mutex_lock(&mutex));
    emit(pthread_cond_timedwait(&condition,&mutex,&invalid));emit(pthread_mutex_unlock(&mutex));
    emit(pthread_mutex_lock(&mutex));
    emit(pthread_cond_timedwait(&condition,&mutex,&huge));emit(pthread_mutex_unlock(&mutex));
    emit(pthread_mutex_lock(&mutex));
    emit(pthread_cond_timedwait(&condition,&mutex,&expired));emit(pthread_mutex_trylock(&mutex));emit(pthread_mutex_unlock(&mutex));
    emit(pthread_mutex_lock(&mutex));
    struct timespec deadline,after;condition_deadline(CLOCK_MONOTONIC,&deadline,2000000);
    emit(pthread_cond_timedwait(&condition,&mutex,&deadline));clock_gettime(CLOCK_MONOTONIC,&after);
    emit(after.tv_sec>deadline.tv_sec||(after.tv_sec==deadline.tv_sec&&after.tv_nsec>=deadline.tv_nsec));
    emit(pthread_mutex_unlock(&mutex));emit(pthread_cond_destroy(&condition));
    emit(pthread_cond_init(&condition,NULL));emit(pthread_mutex_lock(&mutex));
    condition_deadline(CLOCK_REALTIME,&deadline,2000000);
    emit(pthread_cond_timedwait(&condition,&mutex,&deadline));clock_gettime(CLOCK_REALTIME,&after);
    emit(after.tv_sec>deadline.tv_sec||(after.tv_sec==deadline.tv_sec&&after.tv_nsec>=deadline.tv_nsec));
    emit(pthread_mutex_unlock(&mutex));emit(pthread_cond_destroy(&condition));
    pthread_mutexattr_t mattr;pthread_mutexattr_init(&mattr);pthread_mutexattr_settype(&mattr,PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_t recursive;pthread_mutex_init(&recursive,&mattr);pthread_mutex_lock(&recursive);pthread_mutex_lock(&recursive);
    emit(pthread_cond_timedwait(&initial,&recursive,&expired));emit(pthread_mutex_unlock(&recursive));
    emit(pthread_mutex_destroy(&recursive));emit(pthread_mutex_unlock(&recursive));emit(pthread_mutex_destroy(&recursive));
    pthread_mutexattr_destroy(&mattr);emit(errno);
    void *library=dlopen("/tmp/java-condition.so.wasm",RTLD_NOW);
    void *(*worker)(void *)=library?(void *(*)(void *))dlsym(library,"java_condition_worker"):NULL;
    emit(library!=NULL);emit(worker!=NULL);
    pthread_condattr_init(&attr);pthread_condattr_setclock(&attr,CLOCK_MONOTONIC);
    emit(pthread_cond_init(&context.condition,&attr));pthread_condattr_destroy(&attr);
    pthread_t threads[4]={0};struct condition_argument arguments[4];unsigned created=0;
    context.complement=~0u;
    for(unsigned at=0;at<4;at++){
        arguments[at]=(struct condition_argument){&context,at};
        int status=pthread_create(&threads[at],NULL,at<2?condition_worker:worker,&arguments[at]);emit(status);if(!status)created++;
    }
    if(created==4){
        while(__atomic_load_n(&context.ready,__ATOMIC_ACQUIRE)!=created)usleep(1000);
        emit(pthread_mutex_lock(&context.mutex));emit(pthread_cond_destroy(&context.condition));
        emit(pthread_mutex_lock(&other));emit(pthread_cond_timedwait(&context.condition,&other,&expired));emit(pthread_mutex_unlock(&other));
        emit(pthread_cond_signal(&context.condition));
        while(!context.pulse)pthread_cond_wait(&context.ack,&context.mutex);
        emit(context.pulse>=1);context.start=1;
        emit(pthread_cond_broadcast(&context.condition));
        emit(pthread_mutex_lock(&other));emit(pthread_cond_timedwait(&context.condition,&other,&expired));emit(pthread_mutex_unlock(&other));
        emit(pthread_cond_destroy(&context.condition)); /* Unblocked workers may still need the mutex. */
        pthread_condattr_init(&attr);pthread_condattr_setclock(&attr,CLOCK_MONOTONIC);
        emit(pthread_cond_init(&context.condition,&attr));pthread_condattr_destroy(&attr);
        emit(pthread_mutex_unlock(&context.mutex));
        for(unsigned at=0;at<4;at++){
            void *result=NULL;emit(pthread_join(threads[at],&result));context.rows[at][6]=(unsigned)(uintptr_t)result;
            for(unsigned word=0;word<8;word++)emit(context.rows[at][word]);
        }
        emit(context.counter);emit(context.complement);emit(pthread_cond_destroy(&context.condition));
        emit(pthread_cond_destroy(&context.ack));emit(pthread_mutex_destroy(&context.mutex));
    }
    emit(library?dlclose(library):99);emit(pthread_cond_destroy(&initial));
    emit(pthread_mutex_destroy(&mutex));emit(pthread_mutex_destroy(&other));
    pthread_condattr_init(&attr);pthread_condattr_setclock(&attr,CLOCK_MONOTONIC);
    emit(pthread_cond_init(&condition,&attr));pthread_condattr_destroy(&attr);
    emit(pthread_mutex_lock(&clockwait_mutex));condition_deadline(CLOCK_REALTIME,&deadline,2000000);
    emit(pthread_cond_clockwait(&condition,&clockwait_mutex,CLOCK_REALTIME,&deadline));
    clock_gettime(CLOCK_REALTIME,&after);
    emit(after.tv_sec>deadline.tv_sec||(after.tv_sec==deadline.tv_sec&&after.tv_nsec>=deadline.tv_nsec));
    emit(pthread_mutex_unlock(&clockwait_mutex));
    emit(pthread_mutex_lock(&clockwait_mutex));
    emit(pthread_cond_clockwait(&condition,&clockwait_mutex,99,&expired));
    emit(pthread_mutex_trylock(&clockwait_mutex));emit(pthread_mutex_unlock(&clockwait_mutex));
    emit(pthread_cond_destroy(&condition));emit(pthread_mutex_destroy(&clockwait_mutex));emit(errno);
    (void)write(1,output,used*sizeof(*output));return 0;
}
