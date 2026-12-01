#include "pthread-rlimit.h"
extern "C" void *java_rlimit_worker(void *pointer){return rlimit_worker(pointer);}
