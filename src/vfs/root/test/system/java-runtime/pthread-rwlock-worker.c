#include "pthread-rwlock.h"
extern "C" void *java_rwlock_worker(void *pointer){return rw_worker(pointer);}
