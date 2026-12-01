/* Observations only. The oldest atexit callback captures after normal cleanup. */
#include "pthread-exit.h"
#include <string.h>
#include <dlfcn.h>

static struct exit_probe probe;
static unsigned output[128], sequence[8], sequence_count, plain[3], plain_count;
static int sequence_token, other_token;
static unsigned tags[] = {200, 201, 202, 203, 300};

static void sequence_callback(void *pointer) {
    unsigned tag = *(unsigned *)pointer;
    if (sequence_count < 8) sequence[sequence_count++] = tag;
    if (tag == 202) {
        (void)__cxa_atexit(sequence_callback, tags + 3, &sequence_token);
        __cxa_finalize(&sequence_token);
        if (sequence_count < 8) sequence[sequence_count++] = 204;
    }
    usleep(1000);
}
static void plain_late(void) { if (plain_count < 3) plain[plain_count++] = 402; usleep(1000); }
static void plain_first(void) { if (plain_count < 3) plain[plain_count++] = 400; }
static void plain_second(void) {
    if (plain_count < 3) plain[plain_count++] = 401;
    output[26] |= atexit(plain_late);
}
static void capture(void) {
    output[27] = plain_count; output[31]++;
    memcpy(output + 32, probe.rows, sizeof(probe.rows));
    memcpy(output + 48, probe.seen, 65 * sizeof(unsigned));
    memcpy(output + 113, sequence, sizeof(sequence));
    memcpy(output + 121, plain, sizeof(plain));
    output[124] = probe.overlaps; output[125] = probe.callback_depth;
    output[126] = (unsigned)probe.active_owner; output[127] = probe.seen[65];
    (void)write(1, output, sizeof(output));
}

int main(void) {
    if (atexit(capture)) return 3;
    void *library = dlopen("/tmp/java-exit.so.wasm", RTLD_NOW | RTLD_LOCAL);
    void *(*foreign)(void *) = library ? (void *(*)(void *))dlsym(library, "java_exit_worker") : NULL;
    void *(*configure)(void *) = library ? (void *(*)(void *))dlsym(library, "java_exit_configure") : NULL;
    output[0] = foreign != NULL; output[1] = configure != NULL;
    if (!foreign || !configure) return 0;
    void *dso = configure(&probe); output[2] = dso != NULL;
    errno = 77;
    output[3] = __cxa_atexit(sequence_callback, tags, &sequence_token);
    output[3] |= __cxa_atexit(sequence_callback, tags + 4, &other_token);
    output[3] |= __cxa_atexit(sequence_callback, tags + 1, &sequence_token);
    output[3] |= __cxa_atexit(sequence_callback, tags + 2, &sequence_token);
    __cxa_finalize(&sequence_token); output[4] = sequence_count;
    output[5] = sequence_count > 5 ? sequence[5] : 0;
    __cxa_finalize(&sequence_token); output[6] = sequence_count;
    __cxa_finalize(&other_token); output[7] = sequence_count;
    output[8] = atexit(NULL); output[9] = errno;
    output[10] = __cxa_atexit(NULL, NULL, &sequence_token); output[11] = errno;
    errno = 77;
    pthread_t ids[4];
    for (unsigned i = 0; i < 66; i++) probe.args[i] = (struct exit_argument){&probe, i};
    for (unsigned i = 0; i < 4; i++) {
        output[13 + i] = pthread_create(ids + i, NULL, i & 1 ? foreign : exit_probe_worker, probe.args + i * 16);
        if (output[13 + i]) return 0;
    }
    output[12] = errno;
    while (__atomic_load_n(&probe.ready, __ATOMIC_ACQUIRE) != 4) usleep(1000);
    __atomic_store_n(&probe.start, 1, __ATOMIC_RELEASE);
    for (unsigned i = 0; i < 4; i++) {
        void *result = NULL;
        output[17 + i] = pthread_join(ids[i], &result); probe.rows[i][3] = (uintptr_t)result;
    }
    __cxa_finalize(&probe.token_a); __cxa_finalize(&probe.token_b);
    output[21] = probe.failures; output[22] = probe.completed; output[23] = probe.nested_status;
    __cxa_finalize(dso); __cxa_finalize(dso);
    output[24] = probe.global_destroyed; output[28] = probe.global_destroyed;
    output[25] = dlclose(library); output[29] = probe.finalized;
    output[30] = sequence_count == 6;
    output[26] = atexit(plain_first);
    output[26] |= atexit(plain_second);
    return 0; /* The production CRT/libc exit path must invoke capture last. */
}
