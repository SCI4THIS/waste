#include "pthread-condition.h"
extern "C" void *java_condition_worker(void *pointer){return condition_worker(pointer);}
