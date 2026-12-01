#include "pthread-once.h"
extern "C" void *java_once_worker(void *argument) { return once_worker(argument); }
extern "C" void java_once_initialize(void) { }
