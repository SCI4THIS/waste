#include "pthread-environment.h"
extern "C" void *java_environment_worker(void *pointer) {
    return environment_probe_worker(pointer);
}
