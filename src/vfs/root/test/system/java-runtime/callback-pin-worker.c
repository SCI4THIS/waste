#include <unistd.h>
#include <stdint.h>
extern "C" int callback_retain(uint32_t) __attribute__((import_module("waste_kernel"),import_name("callback_retain_v1")));
static unsigned counter=100;
static int *unload_report;
extern "C" int java_callback_worker(int value){
    unsigned before=counter++;usleep(1000);return value+(int)before;
}
extern "C" void java_callback_configure(int *report){unload_report=report;}
/* Exercise the loader's explicit teardown hook. This is not evidence for
 * compiler-emitted C++ TLS destructor registration. */
extern "C" void __wasm_call_dtors(void){
    if(unload_report)*unload_report=callback_retain((uintptr_t)java_callback_worker);
}
