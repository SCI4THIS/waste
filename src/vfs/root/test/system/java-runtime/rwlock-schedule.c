/* Private gates in staged providers force publication/timeout/retirement
 * races. No production provider or submodule receives instrumentation. */
#include <pthread.h>
#include <waste/wait.h>
#include <sys/wait.h>
#include <unistd.h>
#include <stdint.h>
static pthread_rwlock_t lock=PTHREAD_RWLOCK_INITIALIZER;
static uint32_t gates[2][6],output[100];static unsigned used;
typedef struct { unsigned reader; int status,unlocked; uint32_t *gate; } argument;
static void emit(unsigned value){output[used++]=value;}
static void set(uint32_t *word){__atomic_store_n(word,1,__ATOMIC_RELEASE);waste_wake_word(word,1);}
static void wait_for(uint32_t *word){while(!__atomic_load_n(word,__ATOMIC_ACQUIRE))waste_wait_word(word,0,WASTE_WAIT_CLOCK_NONE,0);}
static void *worker(void *pointer){
    argument *arg=pointer;struct timespec expired={-1,0};
    arg->status=arg->reader?pthread_rwlock_timedrdlock(&lock,&expired):pthread_rwlock_timedwrlock(&lock,&expired);
    arg->unlocked=arg->status?77:pthread_rwlock_unlock(&lock);
    return (void *)1;
}
static void join(pthread_t thread,argument *arg){
    void *result=NULL;emit(pthread_join(thread,&result));emit((uintptr_t)result);emit(arg->status);emit(arg->unlocked);
}
int main(void){
    for(unsigned test=0;test<3;test++){
        for(unsigned i=0;i<6;i++)gates[0][i]=0;
        emit(pthread_rwlock_init(&lock,NULL));emit(pthread_rwlock_wrlock(&lock));
        lock._reserved=(uint32_t)(uintptr_t)gates[0];
        argument arg={1,-1,-1,gates[0]};pthread_t thread=0;
        emit(pthread_create(&thread,NULL,worker,&arg));wait_for(gates[0]);emit(lock._waiting);
        if(test==0){
            /* Grant before the waiter has enrolled in the kernel. */
            emit(pthread_rwlock_unlock(&lock));emit(lock._readers);emit(pthread_rwlock_destroy(&lock));
            int descriptors[2];emit(pipe(descriptors));pid_t child=fork();
            if(!child){
                uint32_t report[5];
                report[0]=pthread_rwlock_destroy(&lock);report[1]=lock._waiting;report[2]=lock._readers;
                report[3]=pthread_rwlock_trywrlock(&lock);report[4]=pthread_rwlock_unlock(&lock);
                _exit(write(descriptors[1],report,sizeof(report))==sizeof(report)?0:3);
            }
            int status=-1;emit(child>0 && waitpid(child,&status,0)==child && status==0);
            uint32_t report[5]={0};emit(read(descriptors[0],report,sizeof(report))==sizeof(report));
            for(unsigned i=0;i<5;i++)emit(report[i]);
            emit(close(descriptors[0]));emit(close(descriptors[1]));
        }
        set(gates[0]+1);wait_for(gates[0]+2);
        if(test==1){
            /* A raw timeout occurred, but grant wins before queue retirement. */
            emit(pthread_rwlock_unlock(&lock));emit(lock._readers);
        }
        emit(lock._waiting);set(gates[0]+3);wait_for(gates[0]+4);emit(lock._waiting);
        if(test==2){
            /* Timeout wins. Reuse the object before the old call returns. */
            emit(pthread_rwlock_unlock(&lock));emit(pthread_rwlock_destroy(&lock));
            emit(pthread_rwlock_init(&lock,NULL));emit(pthread_rwlock_trywrlock(&lock));emit(pthread_rwlock_unlock(&lock));
        }else emit(pthread_rwlock_destroy(&lock));
        set(gates[0]+5);join(thread,&arg);emit(pthread_rwlock_destroy(&lock));
    }
    /* A timed-out head writer must immediately admit the compatible readers
     * behind it, even though the original reader still holds its lock. */
    for(unsigned i=0;i<2;i++)for(unsigned j=0;j<6;j++)gates[i][j]=0;
    emit(pthread_rwlock_init(&lock,NULL));emit(pthread_rwlock_rdlock(&lock));
    pthread_t threads[2]={0};argument args[2]={{0,-1,-1,gates[0]},{1,-1,-1,gates[1]}};
    lock._reserved=(uint32_t)(uintptr_t)gates[0];
    emit(pthread_create(&threads[0],NULL,worker,&args[0]));wait_for(gates[0]);
    lock._reserved=(uint32_t)(uintptr_t)gates[1];
    emit(pthread_create(&threads[1],NULL,worker,&args[1]));wait_for(gates[1]);emit(lock._waiting);
    set(gates[0]+1);wait_for(gates[0]+2);set(gates[0]+3);wait_for(gates[0]+4);
    emit(lock._readers);emit(lock._waiting);set(gates[0]+5);join(threads[0],&args[0]);
    set(gates[1]+1);wait_for(gates[1]+2);set(gates[1]+3);wait_for(gates[1]+4);
    emit(lock._readers);emit(lock._waiting);set(gates[1]+5);join(threads[1],&args[1]);
    emit(lock._readers);emit(pthread_rwlock_unlock(&lock));emit(pthread_rwlock_destroy(&lock));
    return write(1,output,used*sizeof(*output))==(ssize_t)(used*sizeof(*output))?0:1;
}
