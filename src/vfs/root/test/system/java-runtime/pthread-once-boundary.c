#include <pthread.h>
static pthread_once_t once = PTHREAD_ONCE_INIT;
static void initialize(void) { }
int check_once(void) { return pthread_once(&once, initialize); }
