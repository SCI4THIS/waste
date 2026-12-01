/* Observe explicit linker-template initialization, not independent threads.
 * Keep expected values in tls-template-runtime.wast. */
#include <dlfcn.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include "tls-template.h"

extern void __wasm_init_tls(void *);
typedef void (*init_fn)(void *);
typedef void (*observe_fn)(unsigned *);
typedef void (*seed_fn)(unsigned);
typedef unsigned (*metadata_fn)(void);

static unsigned char storage[2][2][640] __attribute__((aligned(64)));
static unsigned observations[121];
static unsigned cursor;
static unsigned startup_values[10], startup_calls;

__attribute__((constructor)) static void observe_startup(void) {
    java_tls_observe(startup_values);
    startup_calls++;
}

static void record(observe_fn observe, unsigned *saved) {
    unsigned values[10];
    observe(values);
    memcpy(observations + cursor, values, 6 * sizeof(unsigned));
    cursor += 6;
    if (saved) memcpy(saved, values + 6, 4 * sizeof(unsigned));
}

static void retained(const unsigned *addresses) {
    uint64_t wide;
    observations[cursor++] = *(const unsigned *)(uintptr_t)addresses[0];
    observations[cursor++] = *(const unsigned *)(uintptr_t)addresses[1];
    memcpy(&wide, (const void *)(uintptr_t)addresses[2], sizeof(wide));
    observations[cursor++] = (unsigned)wide;
    observations[cursor++] = (unsigned)(wide >> 32);
    observations[cursor++] = *(const unsigned *)(uintptr_t)addresses[3];
    observations[cursor++] = addresses[3] & 63;
}

static int exercise(unsigned module, init_fn init, observe_fn observe,
        seed_fn seed, metadata_fn size, metadata_fn alignment) {
    unsigned addresses[2][4];
    /* Protect this observer from writing outside its fixed probe buffers. */
    unsigned bytes = size();
    observations[cursor++] = bytes;
    observations[cursor++] = alignment();
    if (!bytes || bytes > 512 || alignment() > 64) return -1;
    memset(storage[module], 0xa5, sizeof(storage[module]));
    void *a = storage[module][0] + 64;
    void *b = storage[module][1] + 64;
    init(a);
    record(observe, addresses[0]);
    seed(7);
    usleep(1);
    record(observe, NULL);
    init(b);
    record(observe, addresses[1]);
    seed(19);
    usleep(1);
    record(observe, NULL);
    retained(addresses[0]);
    init(a);
    record(observe, NULL);
    retained(addresses[1]);
    for (unsigned copy = 0; copy < 2; copy++) {
        unsigned base = (unsigned)(uintptr_t)(storage[module][copy] + 64);
        for (unsigned field = 0; field < 4; field++)
            observations[cursor++] = addresses[copy][field] - base;
    }
    unsigned changed = 0;
    for (unsigned copy = 0; copy < 2; copy++) {
        for (unsigned byte = 0; byte < 64; byte++) {
            changed += storage[module][copy][byte] != 0xa5;
            changed += storage[module][copy][576 + byte] != 0xa5;
        }
    }
    observations[cursor++] = changed;
    return 0;
}

int main(void) {
    void *initial_base = java_tls_base();
    if (exercise(0, __wasm_init_tls, java_tls_observe, java_tls_seed,
                 java_tls_size, java_tls_align)) return 2;
    /* Keep the root's alternate template selected while exercising the DSO. */
    void *library = dlopen("/tmp/java-tls.so.wasm", RTLD_NOW | RTLD_LOCAL);
    if (!library) return 3;
    init_fn init = (init_fn)dlsym(library, "__wasm_init_tls");
    observe_fn observe = (observe_fn)dlsym(library, "java_tls_observe");
    seed_fn seed = (seed_fn)dlsym(library, "java_tls_seed");
    metadata_fn size = (metadata_fn)dlsym(library, "java_tls_size");
    metadata_fn alignment = (metadata_fn)dlsym(library, "java_tls_align");
    if (!init || !observe || !seed || !size || !alignment) return 4;
    if (exercise(1, init, observe, seed, size, alignment)) return 5;
    record(java_tls_observe, NULL);
    observations[cursor++] = (unsigned)dlclose(library);
    __wasm_init_tls(initial_base);
    memcpy(observations + cursor, startup_values, 6 * sizeof(unsigned));
    cursor += 6;
    observations[cursor++] = initial_base && !((uintptr_t)initial_base & 63);
    observations[cursor++] = startup_calls;
    return write(1, observations, cursor * sizeof(unsigned)) ==
        (ssize_t)(cursor * sizeof(unsigned)) ? 0 : 6;
}
