#include <pthread.h>

int waste_atfork_boundary(void) {
    return pthread_atfork(0, 0, 0);
}
