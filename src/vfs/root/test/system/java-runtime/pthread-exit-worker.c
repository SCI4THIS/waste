/* Actual compiler-emitted DSO destructor registration, plus C++ callbacks. */
#include "pthread-exit.h"
extern "C" void *__dso_handle;
static exit_probe *context;
struct terminal_object {
    ~terminal_object() {
        if (context) {
            context->global_destroyed++;
            __cxa_finalize(&__dso_handle);
            usleep(1000);
        }
    }
};
static terminal_object terminal;
extern "C" void *java_exit_configure(void *pointer) {
    context = static_cast<exit_probe *>(pointer);
    return &__dso_handle;
}
extern "C" void *java_exit_worker(void *pointer) { return exit_probe_worker(pointer); }
