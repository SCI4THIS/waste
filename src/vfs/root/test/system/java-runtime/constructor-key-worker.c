#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <dlfcn.h>
#include <unistd.h>
#include <errno.h>

static pthread_key_t key;
static uint32_t observations[17];
static uint32_t *observer;
static void *leaf;
static thread_local unsigned marker;

static void callback(void *value) {
    observations[10]++;
    observations[11] = (uint32_t)(uintptr_t)value;
    observations[12] = pthread_getspecific(key) == 0;
    observations[13] = errno;
    observations[15] = marker;
    usleep(1000);
}
extern "C" int java_ctor_marker(void) { return 101; }

__attribute__((constructor)) static void initialize(void) {
    observations[0]++;
    observations[1] = pthread_key_create(&key, callback);
    observations[2] = pthread_setspecific(key, (void *)77);
    const char *mode = getenv("WASTE_CTOR_MODE");
    if (mode && write(1, observations, 3 * sizeof(*observations)) != 3 * sizeof(*observations)) _exit(98);
    void *self = dlopen("/tmp/java-ctor.so.wasm", RTLD_NOW);
    observations[16] = (uint32_t)(uintptr_t)self;
    int (*self_marker)(void) = (int (*)(void))dlsym(self, "java_ctor_marker");
    observations[3] = self_marker ? self_marker() : 0;
    observations[6] = dlclose(self);
    observations[7] = dlclose(self);
    leaf = dlopen("/tmp/java-ctor-leaf.so.wasm", RTLD_NOW);
    int (*leaf_marker)(void) = (int (*)(void))dlsym(leaf, "java_ctor_leaf_marker");
    int (*leaf_runs)(void) = (int (*)(void))dlsym(leaf, "java_ctor_leaf_runs");
    observations[4] = leaf_marker ? leaf_marker() : 0;
    observations[5] = leaf_runs ? leaf_runs() : 0;
    if (mode && !strcmp(mode, "trap")) __builtin_trap();
    if (mode && !strcmp(mode, "yield")) usleep(500000);
    if (mode && !strcmp(mode, "exit")) _exit(23);
}

extern "C" void *java_ctor_start(void *value) {
    observations[8] = pthread_getspecific(key) == 0;
    observations[9] = pthread_setspecific(key, value);
    marker = 71;
    errno = 91;
    return (void *)0x1234;
}
extern "C" uint32_t java_ctor_query(unsigned index) {
    if (index == 14) return (uint32_t)(uintptr_t)pthread_getspecific(key);
    return index < 17 ? observations[index] : 0;
}
extern "C" int java_ctor_release(void) {
    int result = pthread_key_delete(key);
    int closed = dlclose(leaf);
    return result ? result : closed;
}
extern "C" void java_ctor_observer(uint32_t *out) { observer = out; }
extern "C" void __wasm_call_dtors(void) {
    if (observer) *observer = 1;
    else {
        uint32_t unexpected = 0xdeadbeef;
        write(1, &unexpected, sizeof(unexpected));
    }
}
