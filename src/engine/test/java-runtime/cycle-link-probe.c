#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>

static unsigned finishes[2];
static int finish_value[2];

void cycle_note(unsigned member, int value) {
    if (member < 2) {
        finishes[member]++;
        finish_value[member] = value;
    }
}

int main(void) {
    uint32_t observations[14] = {0};
    for (unsigned pass = 0; pass < 2; pass++) {
        void *a = dlopen("cycle-a.so.wasm", RTLD_NOW | RTLD_LOCAL);
        if (!a) return 1;
        void *b = dlopen("cycle-b.so.wasm", RTLD_NOW | RTLD_LOCAL);
        if (!b) return 2;
        int (*observe)(void) = dlsym(b, "cycle_a_observe");
        int (*a_constructed)(void) = dlsym(b, "cycle_a_constructed");
        int (*b_constructed)(void) = dlsym(a, "cycle_b_constructed");
        if (!observe || !a_constructed || !b_constructed || dlclose(a)) return 3;
        if (finishes[0] != pass || finishes[1] != pass) return 4;
        unsigned at = pass * 7;
        observations[at] = (uint32_t)observe();
        observations[at + 1] = (uint32_t)a_constructed();
        observations[at + 2] = (uint32_t)b_constructed();
        if (dlclose(b)) return 5;
        observations[at + 3] = finishes[0];
        observations[at + 4] = finishes[1];
        observations[at + 5] = (uint32_t)finish_value[0];
        observations[at + 6] = (uint32_t)finish_value[1];
    }
    return fwrite(observations, sizeof(*observations), 14, stdout) == 14 ? 0 : 6;
}
