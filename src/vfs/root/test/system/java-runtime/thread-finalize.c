#include "thread-finalize.h"
#include <dlfcn.h>
#include <stdlib.h>
#include <sys/wait.h>

static uint32_t observations[30];
static uint32_t output[52];
static unsigned count;
static unsigned compatibility_calls;
static _Thread_local unsigned marker;
static void (*set_index)(unsigned);
static uint32_t root_tls(void) { return marker; }
static void other_finalizer(void) { }
static void compatibility_callback(void) { compatibility_calls++; }
extern void __cxa_finalize(void *);
static void record(int value) { output[count++] = (uint32_t)value; }
static void *worker(void *argument) {
    unsigned index = (unsigned)(uintptr_t)argument;
    volatile unsigned frame[64];
    frame[63] = index;
    marker = 200 + index;
    set_index(index);
    errno = 90 + index;
    if (index == 2) pthread_exit((void *)(uintptr_t)(0x100 + frame[63]));
    return (void *)(uintptr_t)(0x100 + frame[63]);
}

int main(void) {
    /* An empty static drain must not claim the common v2 dispatcher before
     * this retained private v1 ABI installs its own binding. */
    __cxa_finalize(NULL);
    void *library = dlopen("/tmp/java-finalize.so.wasm", RTLD_NOW);
    if (!library) return 90;
    void (*finish)(void) = (void (*)(void))dlsym(library, "java_finalize_worker");
    void (*configure)(uint32_t *, uint32_t (*)(void)) =
        (void (*)(uint32_t *, uint32_t (*)(void)))dlsym(library, "java_finalize_configure");
    set_index = (void (*)(unsigned))dlsym(library, "java_finalize_set");
    if (!finish || !configure || !set_index) return 91;
    configure(observations, root_tls);
    errno = 88;
    record(thread_set_finalizer(0));
    record(thread_set_finalizer((uint32_t)(uintptr_t)worker));
    record(thread_set_finalizer((uint32_t)(uintptr_t)finish));
    record(thread_set_finalizer((uint32_t)(uintptr_t)finish));
    record(thread_set_finalizer((uint32_t)(uintptr_t)other_finalizer));
    record(errno);
    record(finalize_scope_enter());
    record(thread_set_finalizer((uint32_t)(uintptr_t)finish));
    record(finalize_scope_leave());
    record(dlclose(library)); /* No active DSO frames: the binding retains it. */
    int descriptors[2];
    if (pipe(descriptors)) return 92;
    int child = fork();
    if (child < 0) return 93;
    if (!child) {
        close(descriptors[0]);
        pthread_t thread;
        void *result = 0;
        int create = pthread_create(&thread, 0, worker, (void *)4);
        int join = create ? -1 : pthread_join(thread, &result);
        uint32_t report[10] = {(uint32_t)create, (uint32_t)join, (uint32_t)(uintptr_t)result,
            (uint32_t)thread_set_finalizer((uint32_t)(uintptr_t)finish)};
        for (unsigned i = 0; i < 6; ++i) report[4+i] = observations[24+i];
        if (write(descriptors[1], report, sizeof(report)) != sizeof(report)) _exit(94);
        close(descriptors[1]);
        _exit(0);
    }
    close(descriptors[1]);
    uint32_t child_report[10];
    if (read(descriptors[0], child_report, sizeof(child_report)) != sizeof(child_report)) return 95;
    close(descriptors[0]);
    int status = -1;
    if (waitpid(child, &status, 0) != child || status) return 96;
    for (unsigned i = 0; i < 10; ++i) record(child_report[i]);
    for (unsigned i = 1; i <= 2; ++i) {
        pthread_t thread;
        void *result = 0;
        record(pthread_create(&thread, 0, worker, (void *)(uintptr_t)i));
        record(pthread_join(thread, &result));
        record((int)(uintptr_t)result);
        record(__atomic_load_n(&observations[i*6+5], __ATOMIC_ACQUIRE));
    }
    pthread_t detached;
    pthread_attr_t attr;
    if (pthread_attr_init(&attr) || pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED)) return 97;
    record(pthread_create(&detached, &attr, worker, (void *)3));
    pthread_attr_destroy(&attr);
    while (!__atomic_load_n(&observations[23], __ATOMIC_ACQUIRE)) usleep(1000);
    record(observations[23]);
    record(dlclose(library));
    record(observations[24]); /* Child cleanup changed only its private graph. */
    for (unsigned i = 6; i < 24; ++i) record(observations[i]);
    record(atexit(compatibility_callback));
    __cxa_finalize(NULL);
    record(compatibility_calls);
    /* Retain private v1 ownership through nonempty static finalization too. */
    if (count != 52) return 98;
    return write(1, output, count * sizeof(*output)) == (ssize_t)(count * sizeof(*output)) ? 0 : 99;
}
