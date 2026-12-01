/* Conditions are available only through the shared-v1 provider graph. */
#include <pthread.h>
int java_probe_condition_boundary(pthread_cond_t *condition) {
    return pthread_cond_signal(condition);
}
