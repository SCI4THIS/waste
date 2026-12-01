/* Compile as C++ to exercise a DSO-owned thread_local template and callback. */
#include <pthread.h>
#include <errno.h>
#include <stdint.h>
#include <unistd.h>

static thread_local unsigned local_value = 31;
extern "C" void *java_pthread_worker(void *argument) {
    unsigned *row = static_cast<unsigned *>(argument), tag = row[10];
    volatile unsigned frame = 100 + tag;
    pthread_t self = pthread_self();
    row[0] = (unsigned)self; row[1] = (unsigned)(self >> 32);
    row[2] = (uintptr_t)&frame; row[3] = (uintptr_t)&local_value;
    row[4] = (uintptr_t)__errno_location(); row[5] = errno; row[7] = local_value;
    errno = 70 + tag; local_value += tag;
    while (!__atomic_load_n(row + 11, __ATOMIC_ACQUIRE)) usleep(1000);
    row[6] = errno; row[8] = local_value; row[9] = frame;
    __atomic_store_n(row + 11, 2, __ATOMIC_RELEASE);
    return reinterpret_cast<void *>(static_cast<uintptr_t>(1000 + tag));
}
