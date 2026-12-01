/* Observations only: allocator expectations belong to canonical WAST. */
#include "pthread-allocator.h"
#include <dlfcn.h>
#include <string.h>

/* Probe-only libc observation; not a public SDK heap-management API. */
extern int32_t waste_heap_end(void);

static struct allocator_probe probe;
static unsigned output[64];
static void *fragment[192];

int main(void) {
    pthread_t ids[4];
    struct allocator_argument args[4];
    void *result = 0;
    output[0] = sizeof(void *); output[1] = sizeof(size_t); output[2] = sizeof(pthread_t);
    void *library = dlopen("/tmp/java-allocator.so.wasm", RTLD_NOW | RTLD_LOCAL);
    void *(*foreign)(void *) = library ? (void *(*)(void *))dlsym(library, "java_allocator_worker") : 0;
    output[3] = foreign != 0;
    if (!foreign) goto finish;
    errno = 77;
    unsigned heap_before = (unsigned)waste_heap_end();
    for (unsigned i = 0; i < 192; i++) fragment[i] = malloc(32);
    for (unsigned i = 0; i < 192; i += 2) { free(fragment[i]); fragment[i] = 0; }
    for (unsigned i = 0; i < 4; i++) {
        args[i] = (struct allocator_argument){&probe, i};
        output[4 + i] = pthread_create(ids + i, 0, i & 1 ? foreign : allocator_probe_worker, args + i);
        if (output[4 + i]) goto finish;
    }
    while (__atomic_load_n(&probe.ready, __ATOMIC_ACQUIRE) != 4) usleep(1000);
    __atomic_store_n(&probe.start, 1, __ATOMIC_RELEASE);
    for (unsigned i = 0; i < 4; i++) {
        output[8 + i * 2] = pthread_join(ids[i], &result);
        output[9 + i * 2] = (uintptr_t)result;
    }
    output[16] = errno;
    output[17] = malloc(SIZE_MAX) == 0; output[18] = errno;
    void *unchanged = (void *)(uintptr_t)0x1234;
    errno = 55;
    output[19] = posix_memalign(&unchanged, 3, 16);
    output[20] = unchanged == (void *)(uintptr_t)0x1234; output[21] = errno;
    output[22] = aligned_alloc(128, 130) == 0; output[23] = errno;
    output[24] = __atomic_load_n(&probe.finished, __ATOMIC_ACQUIRE);
    for (unsigned i = 0; i < 192; i++) free(fragment[i]);
    errno = 77;
    unsigned reclaim_limit = (unsigned)waste_heap_end();
    unsigned reclaimed = reclaim_limit - heap_before;
    void *coalesced = malloc(reclaimed > 64 ? reclaimed / 2 : 32);
    output[30] = coalesced && (unsigned)waste_heap_end() == reclaim_limit;
    free(coalesced);
    void *reuse = malloc(131072);
    output[25] = reuse != 0; free(reuse);
    reuse = malloc(0); output[26] = reuse != 0; free(reuse);
    reuse = realloc(0, 16); output[27] = reuse != 0;
    output[28] = realloc(reuse, 0) == 0;
    output[29] = dlclose(library);
    output[31] = errno;
finish:
    memcpy(output + 32, probe.rows, sizeof(probe.rows));
    return write(1, output, sizeof(output)) == sizeof(output) ? 0 : 3;
}
