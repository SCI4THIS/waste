#include <pthread.h>
static pthread_rwlock_t lock=PTHREAD_RWLOCK_INITIALIZER;
int check_rwlock(void){return pthread_rwlock_rdlock(&lock);}
