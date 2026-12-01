#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <dlfcn.h>
#include <unistd.h>

static uint32_t output[32], dtors;
static unsigned count;
static void record(int value) { output[count++] = (uint32_t)value; }
int main(int argc, char **argv) {
    if (argc > 1 && setenv("WASTE_CTOR_MODE", argv[1], 1)) return 90;
    void *library = dlopen("/tmp/java-ctor.so.wasm", RTLD_NOW);
    if (argc > 1 && strcmp(argv[1], "yield")) {
        uint32_t unexpected = 0xbad;
        write(1, &unexpected, sizeof(unexpected));
        return 91;
    }
    record(library != 0);
    if (!library) return 92;
    uint32_t (*query)(unsigned) = (uint32_t (*)(unsigned))dlsym(library, "java_ctor_query");
    int (*release)(void) = (int (*)(void))dlsym(library, "java_ctor_release");
    void *(*start)(void *) = (void *(*)(void *))dlsym(library, "java_ctor_start");
    void (*observe)(uint32_t *) = (void (*)(uint32_t *))dlsym(library, "java_ctor_observer");
    if (!query || !release || !start || !observe) return 93;
    observe(&dtors);
    for (unsigned i = 0; i < 8; i++) record(query(i));
    record((uintptr_t)library == query(16));
    void *again = dlopen("/tmp/java-ctor.so.wasm", RTLD_NOW);
    record(again == library);
    record(query(0));
    record(dlclose(again));
    record(dlclose(library));
    pthread_t thread;
    void *result = 0;
    record(pthread_create(&thread, 0, start, (void *)42));
    record(pthread_join(thread, &result));
    record((int)(uintptr_t)result);
    for (unsigned i = 8; i < 16; i++) record(query(i));
    record(release());
    record(dlclose(library));
    record(dtors);
    if (count != 28) return 94;
    return write(1, output, count * sizeof(*output)) == (ssize_t)(count * sizeof(*output)) ? 0 : 95;
}
