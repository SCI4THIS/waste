#include "pthread-semaphore.h"
extern "C" void *java_semaphore_worker(void *pointer){return semaphore_worker(pointer);}
