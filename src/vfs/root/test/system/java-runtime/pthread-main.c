/* Observations only; pthread-runtime.wast owns the expected outcomes. */
#include <pthread.h>
#include <errno.h>
#include <stdint.h>
#include <unistd.h>
#include <dlfcn.h>
#include <string.h>

static _Thread_local unsigned local_value = 17;
static unsigned output[112], rows[4][12], started, constructor_calls;

__attribute__((constructor)) static void process_constructor(void) { constructor_calls++; }

static void *worker(void *argument) {
    unsigned *row = argument, tag = row[10];
    volatile unsigned frame = 100 + tag;
    pthread_t self = pthread_self();
    row[0] = (unsigned)self; row[1] = (unsigned)(self >> 32);
    row[2] = (uintptr_t)&frame; row[3] = (uintptr_t)&local_value;
    row[4] = (uintptr_t)__errno_location(); row[5] = errno; row[7] = local_value;
    errno = 70 + tag;
    local_value += tag;
    if (tag == 4) {
        while (!__atomic_load_n(row + 11, __ATOMIC_ACQUIRE)) usleep(1000);
    } else usleep(1000);
    row[6] = errno; row[8] = local_value; row[9] = frame;
    if (tag == 4) __atomic_store_n(row + 11, 2, __ATOMIC_RELEASE);
    else __atomic_fetch_add(&started, 1, __ATOMIC_RELEASE);
    if (tag == 2) pthread_exit((void *)(uintptr_t)(1000 + tag));
    return (void *)(uintptr_t)(1000 + tag);
}

int main(void) {
    pthread_attr_t attr;
    pthread_t ids[4] = {0}, invalid = UINT64_C(0x1122334455667788);
    size_t size = 0;
    int state = -1;
    volatile unsigned frame = 99;
    void *result = 0;
    output[0] = sizeof(pthread_t); output[1] = sizeof(pthread_attr_t);
    output[2] = pthread_attr_init(&attr);
    output[3] = pthread_attr_getstacksize(&attr, &size); output[4] = size;
    output[5] = pthread_attr_getguardsize(&attr, &size); output[6] = size;
    output[7] = pthread_attr_setstacksize(&attr, 1);
    output[8] = pthread_attr_setdetachstate(&attr, 99);
    output[9] = pthread_attr_setstacksize(&attr, 65536);
    output[10] = pthread_attr_setguardsize(&attr, 1);
    output[11] = pthread_attr_getstacksize(&attr, &size); output[12] = size;
    output[13] = pthread_attr_getguardsize(&attr, &size); output[14] = size;
    output[15] = pthread_attr_getdetachstate(&attr, &state); output[16] = state;
    pthread_t self = pthread_self();
    output[17] = (unsigned)self; output[18] = (unsigned)(self >> 32);
    output[19] = (uintptr_t)&frame; output[20] = (uintptr_t)&local_value;
    output[21] = (uintptr_t)__errno_location();
    void *library = dlopen("/tmp/java-pthread.so.wasm", RTLD_NOW | RTLD_LOCAL);
    void *(*foreign)(void *) = library ? (void *(*)(void *))dlsym(library, "java_pthread_worker") : 0;
    output[22] = foreign != 0;
    if (!foreign) goto finish;
    errno = 55;
    for (unsigned i = 0; i < 4; i++) rows[i][10] = i + 1;
    output[23] = pthread_create(ids, 0, worker, rows[0]);
    output[24] = pthread_create(ids + 1, &attr, worker, rows[1]);
    output[25] = pthread_create(ids + 2, &attr, foreign, rows[2]);
    output[26] = errno; output[27] = local_value;
    if (output[23] || output[24] || output[25]) goto finish;
    output[60] = dlclose(library); output[61] = errno;
    errno = 55;
    __atomic_store_n(rows[2] + 11, 1, __ATOMIC_RELEASE);
    output[28] = pthread_join(ids[0], &result); output[29] = (uintptr_t)result;
    output[30] = pthread_join(ids[1], &result); output[31] = (uintptr_t)result;
    output[32] = pthread_join(ids[2], &result); output[33] = (uintptr_t)result;
    output[34] = errno; output[35] = local_value;
    output[36] = __atomic_load_n(&started, __ATOMIC_ACQUIRE);
    output[37] = pthread_join(ids[0], 0);
    output[38] = pthread_attr_destroy(&attr);
    output[39] = pthread_create(&invalid, &attr, worker, rows[0]);
    output[40] = (unsigned)invalid; output[41] = (unsigned)(invalid >> 32);
    output[42] = pthread_equal(self, pthread_self()); output[43] = pthread_equal(ids[0], ids[1]);
    output[44] = pthread_attr_init(&attr);
    output[45] = pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    output[46] = pthread_create(ids + 3, &attr, worker, rows[3]);
    if (output[46]) goto finish;
    output[47] = pthread_detach(ids[3]); output[48] = pthread_join(ids[3], 0);
    __atomic_store_n(rows[3] + 11, 1, __ATOMIC_RELEASE);
    while (__atomic_load_n(rows[3] + 11, __ATOMIC_ACQUIRE) != 2) usleep(1000);
    usleep(1000);
    output[49] = rows[3][11]; output[50] = pthread_attr_destroy(&attr);
    output[62] = dlclose(library); output[63] = errno;
finish:
    output[51] = constructor_calls;
    for (unsigned i = 0; i < 4; i++) {
        output[52 + i * 2] = (unsigned)ids[i]; output[53 + i * 2] = (unsigned)(ids[i] >> 32);
    }
    memcpy(output + 64, rows, sizeof(rows));
    return write(1, output, sizeof(output)) == sizeof(output) ? 0 : 3;
}
