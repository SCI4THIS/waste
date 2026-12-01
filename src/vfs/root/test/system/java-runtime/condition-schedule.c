/* Private scheduling companion. An instrumented staged provider gates the
 * publication/park and completion/reacquisition boundaries using _reserved[0].
 * No production condition API or provider interprets that reserved word. */
#include <pthread.h>
#include <waste/wait.h>
#include <stdint.h>
#include <unistd.h>
#include <errno.h>
struct schedule_context {
    pthread_cond_t condition;
    pthread_mutex_t mutex;
    uint32_t gate[3],returned,error;
    unsigned mode;
};
static struct schedule_context context;
static unsigned output[59],used;
static void emit(unsigned value){output[used++]=value;}
static void await_word(uint32_t *word){
    while(!__atomic_load_n(word,__ATOMIC_ACQUIRE))waste_wait_word(word,0,WASTE_WAIT_CLOCK_NONE,0);
}
static void *waiter(void *argument){
    struct schedule_context *probe=(struct schedule_context *)argument;
    pthread_mutex_lock(&probe->mutex);errno=81+probe->mode;
    struct timespec deadline={-1,0};
    if(!probe->mode){
        clock_gettime(CLOCK_MONOTONIC,&deadline);deadline.tv_nsec+=50000000;
        if(deadline.tv_nsec>=1000000000){deadline.tv_sec++;deadline.tv_nsec-=1000000000;}
    }
    int status=pthread_cond_timedwait(&probe->condition,&probe->mutex,&deadline);
    probe->error=errno;pthread_mutex_unlock(&probe->mutex);
    __atomic_store_n(&probe->returned,1,__ATOMIC_RELEASE);
    return(void *)(uintptr_t)status;
}
int main(void){
    for(unsigned mode=0;mode<4;mode++){
        context=(struct schedule_context){0};context.mode=mode;errno=77;
        pthread_condattr_t attr;pthread_condattr_init(&attr);pthread_condattr_setclock(&attr,CLOCK_MONOTONIC);
        pthread_cond_init(&context.condition,&attr);pthread_condattr_destroy(&attr);
        context.condition._reserved[0]=(uint32_t)(uintptr_t)context.gate;
        pthread_t thread;emit(pthread_create(&thread,NULL,waiter,&context));
        await_word(context.gate);emit(pthread_mutex_lock(&context.mutex));
        emit(pthread_cond_destroy(&context.condition));
        if(mode==0||mode==2){
            emit(pthread_cond_signal(&context.condition));
            int destroyed=pthread_cond_destroy(&context.condition);emit(destroyed);
            emit(destroyed ? destroyed : pthread_cond_init(&context.condition,NULL));
        }
        __atomic_store_n(context.gate+1,1,__ATOMIC_RELEASE);waste_wake_word(context.gate+1,1);
        await_word(context.gate+2); /* Waiter unlinked; reacquisition still needs our mutex. */
        emit(__atomic_load_n(&context.returned,__ATOMIC_ACQUIRE));
        int destroyed=pthread_cond_destroy(&context.condition);emit(destroyed);
        emit(destroyed ? destroyed : pthread_cond_init(&context.condition,NULL));
        if(mode==3)emit(pthread_cond_signal(&context.condition));
        emit(pthread_mutex_unlock(&context.mutex));
        void *result=NULL;emit(pthread_join(thread,&result));emit((unsigned)(uintptr_t)result);emit(context.error);
        emit(pthread_cond_destroy(&context.condition));emit(pthread_mutex_destroy(&context.mutex));emit(errno);
    }
    (void)write(1,output,used*sizeof(*output));return 0;
}
