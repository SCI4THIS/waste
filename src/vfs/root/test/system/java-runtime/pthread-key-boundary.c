#include <pthread.h>
int key_declarations(pthread_key_t *key, void (*destructor)(void *)) {
    int status = pthread_key_create(key, destructor);
    status += pthread_setspecific(*key, pthread_getspecific(*key));
    return status + pthread_key_delete(*key);
}
