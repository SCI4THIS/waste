/* Capture observations only; compiler-abi.wast owns runtime expectations. */
#include <dlfcn.h>
#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

typedef int (*java_probe_callback)(int, long long);
typedef double (*java_probe_mixed)(int, long long, float, double,
                                  uint32_t *, java_probe_callback);
static uint32_t observations[24];

static int notify(int a, long long b) {
    observations[16]++;
    observations[17] = (uint32_t)usleep(1000);
    return a + (int)(b >> 32) + (int)(uint32_t)b + 4;
}

int main(int argc, char **argv) {
    volatile uint32_t cookie = 54321;
    double results[2] = {0, 0};
    void *library;
    java_probe_mixed function = 0;
    (void)argc;
    (void)argv;
    observations[0] = sizeof(void *);
    observations[1] = sizeof(long);
    observations[2] = sizeof(long long);
    observations[3] = sizeof(pthread_t);
    observations[4] = sizeof(pthread_mutex_t);
    observations[5] = sizeof(time_t);
    observations[6] = sizeof(off_t);
    observations[7] = _Alignof(double);
#ifdef JAVA_PROBE_FOREIGN_DSO
    void *foreign = dlopen("/tmp/java-foreign.so.wasm", RTLD_NOW);
    uint32_t admitted = foreign != 0;
    FILE *profile = fopen("/tmp/java-profile.bin", "wb");
    if (profile) {
        fwrite(&admitted, sizeof(admitted), 1, profile);
        fclose(profile);
    }
    if (foreign) dlclose(foreign);
#endif
    library = dlopen("/tmp/java-callback.so.wasm", RTLD_NOW);
    observations[8] = library != 0;
    if (library) function = (java_probe_mixed)dlsym(library, "java_probe_mixed");
    observations[9] = function != 0;
    if (function) {
        results[0] = function(-7, 4294967301LL, 1.5f, 2.25, observations, notify);
        results[1] = function(-7, 4294967301LL, 1.5f, 2.25, observations, notify);
        observations[18] = cookie;
        observations[19] = observations[19] != (uint32_t)(uintptr_t)&cookie;
        observations[20] = observations[20] == (uint32_t)(uintptr_t)__errno_location();
    }
    observations[21] = library ? (uint32_t)dlclose(library) : UINT32_MAX;
    observations[22] = sizeof(java_probe_callback);
    observations[23] = 0x4a415641;
    fwrite(observations, sizeof(observations), 1, stdout);
    fwrite(results, sizeof(results), 1, stdout);
    return 0;
}
