#include "pthread-key.h"
#include <errno.h>
#include <dlfcn.h>
#include <sys/wait.h>

static uint32_t output[256];
static unsigned count;
static pthread_key_t plain, key;
static key_stats stats;
static key_payload payload;
static uint32_t ready, go;
static uint32_t second_ready, second_go;
static key_stats second_stats;
static key_payload second_payload;
static pthread_t initial_tid;
static int initial_report;
static unsigned global_scope_visible, local_scope_hidden, local_handle_visible;
static unsigned global_promotion_visible;
static void record(int value) { output[count++] = (uint32_t)value; }
static void *basic(void *argument) {
    (void)argument;
    int clear = pthread_getspecific(plain) == 0;
    int set = pthread_setspecific(plain, (void *)0xbeef);
    return (void *)(uintptr_t)(clear && !set && pthread_getspecific(plain) == (void *)0xbeef);
}
static void *worker(void *argument) {
    errno = 91;
    if (pthread_setspecific(key, payload.mode == 5 ? 0 : argument)) return (void *)999;
    if (payload.mode == 1) pthread_exit((void *)0x1234);
    return (void *)0x1234;
}
static void *join_initial(void *argument) {
    (void)argument;
    void *result = 0;
    int joined = pthread_join(initial_tid, &result);
    uint32_t report[] = {(uint32_t)joined, (uint32_t)(uintptr_t)result,
        stats.calls, stats.cleared, stats.sets, stats.tls_calls};
    if (write(initial_report, report, sizeof(report)) != sizeof(report)) _exit(102);
    close(initial_report);
    return 0;
}
static void run_key(void (*destructor)(void *), unsigned limit, unsigned mode) {
    stats = (key_stats){0};
    payload = (key_payload){&key, &stats, &ready, &go, limit, mode, -1};
    record(pthread_key_create(&key, destructor));
    pthread_t thread;
    void *result = 0;
    record(pthread_create(&thread, 0, worker, &payload));
    record(pthread_join(thread, &result));
    record((int)(uintptr_t)result);
    record(stats.calls); record(stats.cleared); record(stats.sets);
    record(stats.deleted); record(stats.tls_calls); record(stats.error);
    record(pthread_key_delete(key));
}

int main(void) {
    int descriptors[2];
    errno = 88;
    record(sysconf(_SC_THREAD_KEYS_MAX));
    record(sysconf(_SC_THREAD_DESTRUCTOR_ITERATIONS));
    record(sysconf(_SC_THREAD_STACK_MIN));
    record(sysconf(_SC_THREAD_THREADS_MAX));
    record(pthread_key_create(0, 0));
    record(pthread_key_create(&plain, 0));
    record(pthread_getspecific(plain) == 0);
    record(pthread_setspecific(plain, (void *)0xcafe));
    pthread_t thread;
    void *result = 0;
    record(pthread_create(&thread, 0, basic, 0));
    record(pthread_join(thread, &result));
    record((int)(uintptr_t)result);
    record(pthread_getspecific(plain) == (void *)0xcafe);
    pthread_key_t stale = plain;
    record(pthread_key_delete(plain));
    record(pthread_key_delete(stale));
    record(pthread_setspecific(stale, (void *)123));
    record(pthread_getspecific(stale) == 0);
    record(pthread_key_create(&plain, 0));
    record(plain != stale);
    record(pthread_getspecific(plain) == 0);
    record(pthread_key_delete(plain));
    record(errno);
    pthread_key_t keys[PTHREAD_KEYS_MAX];
    unsigned admitted = 0, deleted = 0;
    for (unsigned i = 0; i < PTHREAD_KEYS_MAX; i++) admitted += pthread_key_create(&keys[i], 0) == 0;
    pthread_key_t untouched = 0x123456;
    record(admitted);
    record(pthread_key_create(&untouched, 0));
    record(untouched == 0x123456);
    for (unsigned i = 0; i < PTHREAD_KEYS_MAX; i++) deleted += pthread_key_delete(keys[i]) == 0;
    record(deleted);

    void *library = dlopen("/tmp/java-keys.so.wasm", RTLD_NOW | RTLD_GLOBAL);
    if (!library) return 90;
    void (*destructor)(void *) = (void (*)(void *))dlsym(library, "java_key_destructor");
    if (!destructor) return 91;
    global_scope_visible = dlsym(RTLD_DEFAULT, "java_key_destructor") == (void *)destructor;
    run_key(destructor, 3, 0);       /* Repeat with clear-before-call. */
    run_key(destructor, 99, 1);      /* Bounded restore, explicit pthread_exit. */
    run_key(destructor, 1, 2);       /* Deleting one's own definition is safe. */
    run_key(destructor, 1, 5);       /* NULL values never invoke a destructor. */
    void *importer = dlopen("/tmp/java-key-import.so.wasm", RTLD_NOW);
    if (!importer) return 92;
    local_scope_hidden = dlsym(RTLD_DEFAULT, "java_key_import_address") == NULL;
    (void)dlerror();
    uint32_t (*address)(void) = (uint32_t (*)(void))dlsym(importer, "java_key_import_address");
    local_handle_visible = address != NULL;
    if (!address) return 93;
    void *promoted = dlopen("/tmp/java-key-import.so.wasm", RTLD_NOW | RTLD_GLOBAL);
    global_promotion_visible = promoted == importer &&
        dlsym(RTLD_DEFAULT, "java_key_import_address") == (void *)address;
    if (promoted && dlclose(promoted)) return 116;
    record(dlclose(library));       /* Static import edge keeps the provider. */
    run_key((void (*)(void *))(uintptr_t)address(), 1, 0);
    if (pipe(descriptors)) return 108;
    int import_child = fork();
    if (import_child < 0) return 109;
    if (!import_child) {
        close(descriptors[0]);
        uint32_t import_report[3];
        import_report[0] = (uint32_t)dlclose(library);
        import_report[1] = (uint32_t)dlclose(importer);
        import_report[2] = (uint32_t)dlclose(library);
        if (write(descriptors[1], import_report, sizeof(import_report)) != sizeof(import_report)) _exit(110);
        close(descriptors[1]); _exit(0);
    }
    close(descriptors[1]);
    uint32_t import_report[3];
    if (read(descriptors[0], import_report, sizeof(import_report)) != sizeof(import_report)) return 111;
    close(descriptors[0]);
    int import_status = -1;
    if (waitpid(import_child, &import_status, 0) != import_child || import_status) return 112;
    for (unsigned i = 0; i < 3; i++) record(import_report[i]);
    record(dlclose(importer));

    /* Closing the last static importer also retires its provider, whose
     * explicit handle was closed above. The next independent key/fork case
     * needs a fresh live callback, not that retired table address. */
    library = dlopen("/tmp/java-keys.so.wasm", RTLD_NOW | RTLD_GLOBAL);
    if (!library) return 117;
    destructor = (void (*)(void *))dlsym(library, "java_key_destructor");
    if (!destructor) return 118;

    if (pipe(descriptors)) return 94;
    stats = (key_stats){0};
    payload = (key_payload){&key, &stats, &ready, &go, 1, 4, descriptors[1]};
    record(pthread_key_create(&key, destructor));
    record(pthread_create(&thread, 0, worker, &payload));
    result = 0;
    record(pthread_join(thread, &result));
    record((int)(uintptr_t)result);
    record(stats.calls); record(stats.cleared); record(stats.child_ok);
    uint32_t report[3];
    if (read(descriptors[0], report, sizeof(report)) != sizeof(report)) return 95;
    close(descriptors[0]); close(descriptors[1]);
    for (unsigned i = 0; i < 3; i++) record(report[i]);
    record(pthread_key_delete(key));

    if (pipe(descriptors)) return 103;
    stats = (key_stats){0};
    payload = (key_payload){&key, &stats, &ready, &go, 3, 0, -1};
    record(pthread_key_create(&key, destructor));
    int initial_child = fork();
    if (initial_child < 0) return 104;
    if (!initial_child) {
        close(descriptors[0]);
        initial_tid = pthread_self();
        initial_report = descriptors[1];
        if (pthread_setspecific(key, &payload) || pthread_create(&thread, 0, join_initial, 0)) _exit(105);
        pthread_exit((void *)0xabcd);
    }
    close(descriptors[1]);
    uint32_t initial_values[6];
    if (read(descriptors[0], initial_values, sizeof(initial_values)) != sizeof(initial_values)) return 106;
    close(descriptors[0]);
    int initial_status = -1;
    if (waitpid(initial_child, &initial_status, 0) != initial_child || initial_status) return 107;
    for (unsigned i = 0; i < 6; i++) record(initial_values[i]);
    record(pthread_key_delete(key));

    ready = go = 0;
    stats = (key_stats){0};
    payload = (key_payload){&key, &stats, &ready, &go, 1, 3, -1};
    record(pthread_key_create(&key, destructor));
    record(pthread_create(&thread, 0, worker, &payload));
    pthread_t second;
    second_stats = (key_stats){0};
    second_payload = (key_payload){&key, &second_stats, &second_ready, &second_go, 1, 3, -1};
    record(pthread_create(&second, 0, worker, &second_payload));
    key_await(&ready);
    key_await(&second_ready);
    record(pthread_key_delete(key));
    admitted = deleted = 0;
    for (unsigned i = 0; i < PTHREAD_KEYS_MAX; i++) admitted += pthread_key_create(&keys[i], 0) == 0;
    record(admitted);               /* Retired borrows do not consume live keys. */
    untouched = 0x123456;
    record(pthread_key_create(&untouched, destructor));
    record(untouched == 0x123456);   /* Failed admission releases its new lease. */
    record(dlclose(library));       /* The suspended callback retains its code. */
    /* Leave the child room to admit a destructor key as its first key API. */
    if (pthread_key_delete(keys[0])) return 113;
    deleted = 1;
    if (pipe(descriptors)) return 96;
    int child = fork();
    if (child < 0) return 97;
    if (!child) {
        close(descriptors[0]);
        errno = 77;
        uint32_t child_report[4];
        pthread_key_t child_key = 0;
        child_report[0] = (uint32_t)pthread_key_create(&child_key, destructor);
        child_report[1] = child_report[0] ? (uint32_t)-1 : (uint32_t)pthread_key_delete(child_key);
        child_report[2] = (uint32_t)dlclose(library);
        child_report[3] = (uint32_t)errno;
        if (write(descriptors[1], child_report, sizeof(child_report)) != sizeof(child_report)) _exit(98);
        close(descriptors[1]); _exit(0);
    }
    close(descriptors[1]);
    uint32_t child_report[4];
    if (read(descriptors[0], child_report, sizeof(child_report)) != sizeof(child_report)) return 99;
    close(descriptors[0]);
    int status = -1;
    if (waitpid(child, &status, 0) != child || status) return 100;
    for (unsigned i = 0; i < 4; i++) record(child_report[i]);
    record(dlclose(library));
    key_notify(&go);
    result = 0;
    record(pthread_join(thread, &result));
    record((int)(uintptr_t)result);
    record(stats.calls); record(stats.cleared);
    record(dlclose(library));
    key_notify(&second_go);
    result = 0;
    record(pthread_join(second, &result));
    record((int)(uintptr_t)result);
    record(second_stats.calls); record(second_stats.cleared);
    for (unsigned i = 1; i < PTHREAD_KEYS_MAX; i++) deleted += pthread_key_delete(keys[i]) == 0;
    record(deleted);
    record(dlclose(library));
    record(global_scope_visible);
    record(local_scope_hidden);
    record(local_handle_visible);
    record(global_promotion_visible);
    return write(1, output, count * sizeof(*output)) == (ssize_t)(count * sizeof(*output)) ? 0 : 101;
}
