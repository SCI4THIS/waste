/* Explicit exit seals registration before waiting for an already-owned FILE.
 * The worker captures observations after it sees admission close. */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <errno.h>
#include <unistd.h>

extern FILE *waste_fmemopen(void *, uint32_t, uint32_t, uint32_t);
static FILE *stream;
static unsigned ready, begin, checkpoint_calls, late_calls;
static char backing[32];

static void checkpoint(void) {
    __atomic_add_fetch(&checkpoint_calls, 1, __ATOMIC_RELEASE);
    __atomic_store_n(&begin, 1, __ATOMIC_RELEASE);
    /* Admit real work while the drain is active, before checking its seal. */
    usleep(2000);
}
static void late(void) { __atomic_add_fetch(&late_calls, 1, __ATOMIC_RELEASE); }
static void *registrar(void *unused) {
    (void)unused;
    flockfile(stream);
    __atomic_store_n(&ready, 1, __ATOMIC_RELEASE);
    while (!__atomic_load_n(&begin, __ATOMIC_ACQUIRE)) usleep(1000);
    unsigned accepted = 0;
    int status;
    while (!(status = atexit(late))) { accepted++; usleep(1000); }
    unsigned observations[4] = {(unsigned)status, (unsigned)errno,
        __atomic_load_n(&checkpoint_calls, __ATOMIC_ACQUIRE),
        accepted > 0 && __atomic_load_n(&late_calls, __ATOMIC_ACQUIRE) == accepted};
    (void)write(1, observations, sizeof(observations));
    funlockfile(stream);
    return NULL;
}
int main(int argc, char **argv) {
    (void)argv;
    stream = waste_fmemopen(backing, sizeof(backing), 0, 2);
    if (!stream || atexit(checkpoint)) return 2;
    pthread_t thread;
    if (pthread_create(&thread, NULL, registrar, NULL)) return 3;
    while (!__atomic_load_n(&ready, __ATOMIC_ACQUIRE)) usleep(1000);
    if (argc > 1) exit(0);
    return 0;
}
