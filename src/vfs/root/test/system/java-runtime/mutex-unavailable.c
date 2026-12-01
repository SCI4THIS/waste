/* Compile-boundary probe: legacy helpers and real shared mutexes are declared.
 * The runtime pthread-mutex probe distinguishes their actual behavior. */
#include <pthread.h>

int java_probe_mutex_boundary(pthread_mutex_t *mutex) {
    return pthread_mutex_lock(mutex);
}
