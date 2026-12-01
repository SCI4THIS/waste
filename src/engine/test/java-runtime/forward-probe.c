#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>

#if defined(__wasm__)
#define FORWARD_DIR "/tmp/"
#else
#define FORWARD_DIR "./"
#endif

typedef int (*forward_call)(int);

int main(void) {
    uint32_t observations[6];
    for (unsigned global = 0; global < 2; global++) {
        void *rogue = dlopen(FORWARD_DIR "forward-rogue.so.wasm",
                             RTLD_NOW | (global ? RTLD_GLOBAL : RTLD_LOCAL));
        void *group = dlopen(FORWARD_DIR "forward-root.so.wasm", RTLD_NOW | RTLD_LOCAL);
        if (!rogue || !group) {
            const char *error = dlerror();
            if (error) fprintf(stderr, "%s\n", error);
            return 1;
        }
        int (*observe)(void) = dlsym(group, "forward_observe");
        int (*constructed)(void) = dlsym(group, "forward_constructed");
        forward_call (*address)(void) = dlsym(group, "forward_address");
        forward_call named = dlsym(global ? rogue : group, "forward_fn");
        if (!observe || !constructed || !address || !named) return 2;
        observations[global * 3] = (uint32_t)observe();
        observations[global * 3 + 1] = (uint32_t)constructed();
        observations[global * 3 + 2] = address() == named;
        if (dlclose(group) || dlclose(rogue)) return 3;
    }
    return fwrite(observations, sizeof(*observations), 6, stdout) == 6 ? 0 : 4;
}
