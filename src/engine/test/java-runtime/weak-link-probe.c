#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>

#ifdef __wasm__
#define FIXTURE_ROOT "/tmp/"
#else
#define FIXTURE_ROOT "./"
#endif

typedef int (*optional_call)(int);

int main(void) {
    uint32_t observations[9] = {0};
    void *strong = dlopen(FIXTURE_ROOT "weak-link-strong.so.wasm", RTLD_NOW | RTLD_LOCAL);
    if (strong) {
        dlclose(strong);
        return 1;
    }
    observations[0] = 1;

    for (unsigned i = 0; i < 3; i++) {
        void *provider = i == 1 ? dlopen(FIXTURE_ROOT "weak-link-provider.so.wasm",
                                        RTLD_NOW | RTLD_GLOBAL) : NULL;
        if (i == 1 && !provider) return 2;
        void *consumer = dlopen(FIXTURE_ROOT "weak-link-consumer.so.wasm", RTLD_NOW | RTLD_LOCAL);
        if (!consumer) return 3;
        int *(*data_address)(void) = dlsym(consumer, "weak_data_address");
        optional_call (*function_address)(void) = dlsym(consumer, "weak_function_address");
        int (*call)(void) = dlsym(consumer, "weak_call");
        if (!data_address || !function_address || !call) return 4;
        int *data = data_address();
        optional_call function = function_address();
        if (provider) {
            observations[3] = data == dlsym(provider, "optional_data");
            observations[4] = function == (optional_call)dlsym(provider, "optional_function");
            if (!data || !function || dlclose(provider)) return 5;
            observations[5] = (uint32_t)*data;
            if (function(7) != call()) return 6;
            observations[6] = (uint32_t)call();
        } else {
            unsigned offset = i == 0 ? 1 : 7;
            observations[offset] = data != NULL;
            observations[offset + 1] = function != NULL;
        }
        if (dlclose(consumer)) return 7;
    }
    return fwrite(observations, sizeof(*observations), 9, stdout) == 9 ? 0 : 8;
}
