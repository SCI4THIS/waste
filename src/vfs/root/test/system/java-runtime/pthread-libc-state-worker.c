#include "pthread-libc-state.h"
extern "C" void *java_libc_state_worker(void *pointer) { return libc_state_worker(pointer); }
