/* Private companion for staged provider gates. Reserved word 0 holds the
 * production fork PID; only unused words 1/2 carry private test gates.
 * Control publication/enrollment and the post/last-consumer lifetime. */
#include <pthread.h>
#include <semaphore.h>
#include <waste/wait.h>
#include <sys/mman.h>
#include <stdint.h>
#include <errno.h>
#include <unistd.h>

static unsigned output[128],used;
static void emit(unsigned value){output[used++]=value;}
static void await_word(uint32_t *word){
    while(!__atomic_load_n(word,__ATOMIC_ACQUIRE))waste_wait_word(word,0,WASTE_WAIT_CLOCK_NONE,0);
}
static void release_word(uint32_t *word){__atomic_store_n(word,1,__ATOMIC_RELEASE);waste_wake_word(word,1);}
static struct {
    sem_t sem;uint32_t gate[2],returned;unsigned mode,status,error;
} context;
static void *waiter(void *unused){
    (void)unused;struct timespec expired={-1,0};errno=80+context.mode;
    context.status=context.mode==1||context.mode==2 ? sem_timedwait(&context.sem,&expired) : sem_wait(&context.sem);
    context.error=errno;release_word(&context.returned);return NULL;
}
static sem_t *mapped;
static uint32_t post_gate[2],consumer_release,consumer_done;
static unsigned consume_status,destroy_status,unmap_status,post_status;
static void *consumer(void *unused){
    (void)unused;consume_status=sem_wait(mapped);await_word(&consumer_release);
    destroy_status=sem_destroy(mapped);unmap_status=munmap(mapped,65536);
    release_word(&consumer_done);return NULL;
}
static void *poster(void *unused){(void)unused;post_status=sem_post(mapped);return NULL;}
int main(void){
    for(unsigned mode=0;mode<4;mode++){
        context=(__typeof__(context)){0};context.mode=mode;errno=77;
        emit(sem_init(&context.sem,0,0));context.sem._reserved[1]=(uintptr_t)context.gate;
        pthread_t thread;emit(pthread_create(&thread,NULL,waiter,NULL));await_word(context.gate);
        emit((unsigned)(__atomic_load_n(&context.sem._state,__ATOMIC_ACQUIRE)>>32));
        emit(sem_destroy(&context.sem));emit(errno);
        if(mode<2)emit(sem_post(&context.sem));else emit(0);
        release_word(context.gate+1);
        if(mode==3){
            int woke;
            do {woke=waste_wake_word((volatile uint32_t *)&context.sem._state,1);if(!woke)usleep(1000);} while(!woke);
            emit(woke);usleep(1000);emit(__atomic_load_n(&context.returned,__ATOMIC_ACQUIRE));
            emit(sem_post(&context.sem));
        }else {emit(0);emit(0);emit(0);}
        emit(pthread_join(thread,NULL));emit(context.status);emit(context.error);
        emit((unsigned)(__atomic_load_n(&context.sem._state,__ATOMIC_ACQUIRE)>>32));
        emit(sem_destroy(&context.sem));
    }
    mapped=mmap(NULL,65536,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    emit(mapped!=MAP_FAILED);if(mapped==MAP_FAILED)return 1;
    emit(sem_init(mapped,0,0));mapped->_reserved[2]=(uintptr_t)post_gate;
    pthread_t consume_thread,post_thread;
    emit(pthread_create(&consume_thread,NULL,consumer,NULL));
    while(!(__atomic_load_n(&mapped->_state,__ATOMIC_ACQUIRE)>>32))usleep(1000);
    emit(pthread_create(&post_thread,NULL,poster,NULL));await_word(post_gate);
    /* Supply an explicit spurious wake even to the negative provider whose
     * wake was delayed. Let the consumer finish and unmap before post resumes. */
    (void)waste_wake_word((volatile uint32_t *)&mapped->_state,1);
    release_word(&consumer_release);await_word(&consumer_done);
    emit(consume_status);emit(destroy_status);emit(unmap_status);
    write(1,output,used*4);used=0;
    release_word(post_gate+1);
    emit(pthread_join(consume_thread,NULL));emit(pthread_join(post_thread,NULL));emit(post_status);
    emit(0x57534d31); /* Returned without touching the unmapped semaphore. */
    return write(1,output,used*4)==(ssize_t)(used*4)?0:1;
}
