/* A dlsym callback with no direct application import edge to retain its code. */
#include "pthread-exit-pin.h"
#include <unistd.h>
static struct exit_pin_probe *context;
extern "C" void java_exit_pin_configure(struct exit_pin_probe *value) { context = value; }
extern "C" void java_exit_pin_callback(void) {
    __atomic_add_fetch(&context->entered, 1, __ATOMIC_RELEASE);
    while (!__atomic_load_n(&context->release, __ATOMIC_ACQUIRE)) usleep(1000);
    __atomic_add_fetch(&context->completed, 1, __ATOMIC_RELEASE);
}
extern "C" void __wasm_call_dtors(void) {
    __atomic_add_fetch(&context->teardown, 1, __ATOMIC_RELEASE);
}
