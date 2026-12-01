/* Assertions are in pthread-mutex-runtime.wast. No allocator/stdio use in
 * workers: this probe establishes mutex semantics, not thread-safe libc. */
#include "pthread-mutex.h"
#include <dlfcn.h>
#include <string.h>

static pthread_mutex_t initial = PTHREAD_MUTEX_INITIALIZER;
static struct mutex_probe probe;
static unsigned output[96];

int main(void) {
    pthread_mutexattr_t attr;
    pthread_mutex_t recursive;
    pthread_t ids[4];
    struct mutex_argument args[4];
    struct timespec expired = {0, 0}, invalid = {0, -1};
    int kind = -1;
    void *result = 0;
    output[0] = sizeof(pthread_mutex_t); output[1] = _Alignof(pthread_mutex_t);
    output[2] = sizeof(pthread_mutexattr_t);
    errno = 77;
    output[3] = pthread_mutex_lock(&initial);
    output[4] = pthread_mutex_trylock(&initial);
    output[5] = pthread_mutex_destroy(&initial);
    output[6] = pthread_mutex_timedlock(&initial, &expired);
    output[7] = pthread_mutex_unlock(&initial);
    output[8] = pthread_mutex_timedlock(&initial, &invalid); /* acquired immediately */
    output[9] = pthread_mutex_unlock(&initial);
    output[10] = pthread_mutex_destroy(&initial);
    output[11] = pthread_mutex_lock(&initial);
    output[12] = pthread_mutex_unlock(&initial);
    output[13] = pthread_mutex_destroy(&initial);
    output[14] = pthread_mutexattr_init(&attr);
    output[15] = pthread_mutexattr_gettype(&attr, &kind); output[16] = kind;
    output[17] = pthread_mutexattr_settype(&attr, 99);
    output[18] = pthread_mutexattr_gettype(&attr, &kind); output[19] = kind;
    output[20] = pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_ERRORCHECK);
    output[21] = pthread_mutex_init(&probe.owned, &attr);
    output[22] = pthread_mutex_lock(&probe.owned);
    output[23] = pthread_mutex_lock(&probe.owned);
    output[24] = pthread_mutex_timedlock(&probe.owned, &expired);
    output[25] = pthread_mutex_trylock(&probe.owned);
    output[26] = pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
    output[27] = pthread_mutex_init(&recursive, &attr);
    output[28] = pthread_mutex_lock(&recursive);
    output[29] = pthread_mutex_trylock(&recursive);
    output[30] = pthread_mutex_timedlock(&recursive, &expired);
    output[31] = pthread_mutex_unlock(&recursive);
    output[32] = pthread_mutex_unlock(&recursive);
    output[33] = pthread_mutex_destroy(&recursive);
    output[34] = pthread_mutex_unlock(&recursive);
    output[35] = pthread_mutex_unlock(&recursive);
    output[36] = pthread_mutex_destroy(&recursive);
    output[37] = pthread_mutexattr_destroy(&attr);
    output[38] = pthread_mutex_init(&initial, &attr);
    output[39] = pthread_mutexattr_gettype(&attr, &kind);
    output[40] = pthread_mutex_init(&probe.lock, 0);
    output[41] = pthread_mutex_lock(&probe.lock);
    output[42] = errno;
    void *library = dlopen("/tmp/java-mutex.so.wasm", RTLD_NOW | RTLD_LOCAL);
    void *(*foreign)(void *) = library ? (void *(*)(void *))dlsym(library, "java_mutex_worker") : 0;
    output[43] = foreign != 0;
    if (!foreign) goto finish;
    probe.complement = ~0u;
    for (unsigned i = 0; i < 4; i++) {
        args[i] = (struct mutex_argument){&probe, i};
        output[44 + i] = pthread_create(ids + i, 0, i & 1 ? foreign : mutex_probe_worker, args + i);
        if (output[44 + i]) goto finish;
    }
    while (__atomic_load_n(&probe.ready, __ATOMIC_ACQUIRE) != 4) usleep(1000);
    usleep(2000);
    output[48] = pthread_mutex_unlock(&probe.lock);
    for (unsigned i = 0; i < 4; i++) {
        output[49 + i * 2] = pthread_join(ids[i], &result);
        output[50 + i * 2] = (uintptr_t)result;
    }
    output[57] = probe.counter; output[58] = probe.complement;
    output[59] = pthread_mutex_destroy(&probe.lock);
    output[60] = pthread_mutex_unlock(&probe.owned);
    output[61] = pthread_mutex_destroy(&probe.owned);
    output[62] = dlclose(library); output[63] = errno;
finish:
    memcpy(output + 64, probe.rows, sizeof(probe.rows));
    return write(1, output, sizeof(output)) == sizeof(output) ? 0 : 3;
}
