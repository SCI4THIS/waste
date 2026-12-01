#include <pthread.h>
static void routine(void *value) { (void)value; }
void check_cleanup_declarations(void) {
    pthread_cleanup_push(routine,0);
    pthread_cleanup_pop(0);
}
