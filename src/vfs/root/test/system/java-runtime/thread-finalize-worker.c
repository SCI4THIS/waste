#include "thread-finalize.h"

static uint32_t *observations;
static uint32_t (*root_tls)(void);
static thread_local unsigned index;
static thread_local unsigned marker;

extern "C" void java_finalize_configure(uint32_t *out, uint32_t (*callback)(void)) {
    observations = out;
    root_tls = callback;
}
extern "C" void java_finalize_set(unsigned value) {
    index = value;
    marker = 100 + value;
}
extern "C" void java_finalize_worker(void) {
    unsigned at = index * 6;
    ++observations[at];
    observations[at + 1] = errno;
    observations[at + 2] = marker;
    observations[at + 3] = root_tls();
    observations[at + 4] = usleep(1000);
    errno = 199;
    __atomic_store_n(&observations[at + 5], 1, __ATOMIC_RELEASE);
}
