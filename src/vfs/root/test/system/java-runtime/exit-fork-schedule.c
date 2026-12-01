/* Staged libc pauses after retaining a callback, before publishing its node.
 * Observe fork's real admission-mutex queue or an already completed snapshot. */
#include <pthread.h>
#include <waste/wait.h>
#include <stdint.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/wait.h>
#include <errno.h>
#include <string.h>
extern void __cxa_finalize(void *);
extern int __cxa_atexit(void (*)(void *), void *, void *);
extern char __dso_handle;
extern void __waste_exit_schedule_set(uint32_t *, unsigned);
extern unsigned __waste_exit_schedule_waiters(void);
extern void __waste_keys_finalize(void);
extern int __cxa_thread_atexit_impl(void (*)(void *), void *, void *);
extern void __waste_cleanup_push_callback(__waste_cleanup_frame *, void (*)(void *), void *, uint32_t);
static uint32_t gate[3], fork_returned;
static unsigned calls, noop_calls, output[18], registration_kind;
static pthread_key_t key;
static int descriptors[2];
static void callback(void) { calls++; }
static void cxx_callback(void *argument) { (*(unsigned *)argument)++; }
static void noop(void) { noop_calls++; }
static void transfer(int fd, unsigned *words, unsigned count, int sending) {
    unsigned at = 0, bytes = count * sizeof(*words);
    while (at < bytes) {
        int status = sending ? write(fd, (char *)words + at, bytes - at) :
            read(fd, (char *)words + at, bytes - at);
        if (status <= 0) _Exit(4);
        at += (unsigned)status;
    }
}
static void *registrar(void *unused) {
    (void)unused;
    errno = 77;
    __waste_cleanup_frame frame = {0};
    if (registration_kind == 0) output[5] = atexit(callback);
    else if (registration_kind == 1) output[5] = __cxa_atexit(cxx_callback, &calls, &__dso_handle);
    else if (registration_kind == 2) output[5] = pthread_key_create(&key, cxx_callback);
    else if (registration_kind == 3) output[5] = __cxa_thread_atexit_impl(cxx_callback, &calls, &__dso_handle);
    else if (registration_kind == 4) __waste_cleanup_push(&frame, cxx_callback, &calls);
    else __waste_cleanup_push_callback(&frame, cxx_callback, &calls, (uint32_t)(uintptr_t)noop);
    output[6] = errno;
    /* The child must snapshot a published peer registration, then repair it
     * before the parent permits that peer to complete its normal cleanup. */
    if (registration_kind >= 3) {
        while (!__atomic_load_n(gate + 2, __ATOMIC_ACQUIRE))
            waste_wait_word(gate + 2, 0, WASTE_WAIT_CLOCK_NONE, 0);
        if (registration_kind >= 4) __waste_cleanup_pop(&frame, 1);
    }
    return NULL;
}
static void *forker(void *unused) {
    (void)unused;
    pid_t child = fork();
    if (child < 0) _Exit(3);
    if (!child) {
        close(descriptors[0]);
        __waste_exit_schedule_set(NULL, 0);
        if (registration_kind == 2) {
            (void)pthread_setspecific(key, &calls);
            __waste_keys_finalize();
            (void)pthread_key_delete(key);
        }
        __cxa_finalize(NULL);
        output[9] = calls;
        unsigned accepted = 0;
        while (accepted < 2048 && !atexit(noop)) accepted++;
        output[10] = accepted; output[11] = errno;
        __cxa_finalize(NULL);
        output[12] = atexit(noop);
        __cxa_finalize(NULL);
        output[13] = noop_calls;
        transfer(descriptors[1], output + 9, 5, 1);
        _Exit(0);
    }
    __atomic_store_n(&fork_returned, 1, __ATOMIC_RELEASE);
    close(descriptors[1]);
    transfer(descriptors[0], output + 9, 5, 0);
    close(descriptors[0]);
    int status;
    if (waitpid(child, &status, 0) != child) _Exit(5);
    output[8] = status;
    return NULL;
}
int main(int argc, char **argv) {
    static const char *kinds[] = {"plain", "cxa", "key", "tls", "cleanup", "paired-first", "paired"};
    if (argc > 1) {
        for (registration_kind = 0; registration_kind < 7; registration_kind++)
            if (!strcmp(argv[1], kinds[registration_kind])) break;
        if (registration_kind == 7) return 10;
    }
    output[17] = registration_kind;
    if (pipe(descriptors)) return 2;
    __waste_exit_schedule_set(gate, registration_kind);
    pthread_t register_thread, fork_thread;
    output[0] = pthread_create(&register_thread, NULL, registrar, NULL);
    if (output[0]) return 6;
    while (!__atomic_load_n(gate, __ATOMIC_ACQUIRE))
        waste_wait_word(gate, 0, WASTE_WAIT_CLOCK_NONE, 0);
    output[1] = pthread_create(&fork_thread, NULL, forker, NULL);
    if (output[1]) return 7;
    for (unsigned i = 0; !__waste_exit_schedule_waiters() &&
            !__atomic_load_n(&fork_returned, __ATOMIC_ACQUIRE); i++) {
        if (i == 10000) _Exit(8);
        usleep(1000);
    }
    output[2] = __waste_exit_schedule_waiters() != 0;
    output[3] = __atomic_load_n(&fork_returned, __ATOMIC_ACQUIRE);
    __atomic_store_n(gate + 1, 1, __ATOMIC_RELEASE);
    waste_wake_word(gate + 1, 1);
    output[7] = pthread_join(fork_thread, NULL);
    __atomic_store_n(gate + 2, 1, __ATOMIC_RELEASE);
    waste_wake_word(gate + 2, 1);
    output[4] = pthread_join(register_thread, NULL);
    __waste_exit_schedule_set(NULL, 0);
    output[14] = calls;
    if (registration_kind == 2) {
        (void)pthread_setspecific(key, &calls);
        __waste_keys_finalize();
        (void)pthread_key_delete(key);
    }
    __cxa_finalize(NULL); output[15] = calls;
    __cxa_finalize(NULL); output[16] = calls;
    return write(1, output, sizeof(output)) == sizeof(output) ? 0 : 9;
}
