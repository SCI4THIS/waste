/* Compile as C++: exercise shared pthread types and DSO-owned code. */
#include "pthread-mutex.h"
extern "C" void *java_mutex_worker(void *argument) {
    return mutex_probe_worker(argument);
}
