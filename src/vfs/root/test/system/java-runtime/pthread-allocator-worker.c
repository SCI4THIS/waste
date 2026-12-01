#include "pthread-allocator.h"
extern "C" void *java_allocator_worker(void *argument) {
    return allocator_probe_worker(argument);
}
