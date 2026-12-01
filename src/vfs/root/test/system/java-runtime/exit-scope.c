/* Independent callback code and finalization home, linked through real C APIs. */
#include "exit-scope.h"
#include <stdlib.h>
#include <stdint.h>
#include <unistd.h>
#include <pthread.h>
extern int __cxa_atexit(void (*)(void *), void *, void *);
extern void __cxa_finalize(void *);
extern char __dso_handle;

#if defined(WASTE_EXIT_SCOPE_HOME)
static struct exit_scope_probe *context;
__attribute__((visibility("default")))
void exit_scope_setup(struct exit_scope_probe *value) { context = value; }
__attribute__((visibility("default")))
void *exit_scope_home(void) { return &__dso_handle; }
__attribute__((visibility("default")))
int exit_scope_cxx(void (*callback)(void *), void *argument) {
    return __cxa_atexit(callback, argument, &__dso_handle);
}
__attribute__((visibility("default")))
int exit_scope_plain(void (*callback)(void)) { return atexit(callback); }
__attribute__((destructor))
static void home_destructor(void) {
    if (!context) return;
    context->home_destroyed++;
    context->order = context->order * 10 + 3;
}
#elif defined(WASTE_EXIT_SCOPE_PROVIDER)
static struct exit_scope_probe *context;
__attribute__((visibility("default")))
void exit_scope_setup(struct exit_scope_probe *value) { context = value; }
__attribute__((visibility("default")))
void exit_scope_callback(void *argument) {
    struct exit_scope_probe *probe = argument;
    probe->cxx_calls++;
    probe->order = probe->order * 10 + 1;
    if (probe->cxx_calls == 1) {
        probe->nested_status = probe->again(exit_scope_callback, probe);
        if (probe->termination_mode) __cxa_finalize(probe->home);
    }
    if (probe->cxx_calls == 1 || probe->termination_mode) {
        __atomic_store_n(&probe->ready, 1, __ATOMIC_RELEASE);
        while (!__atomic_load_n(&probe->release, __ATOMIC_ACQUIRE)) usleep(1000);
        if (probe->termination_mode == 1) pthread_exit((void *)71);
    }
    probe->completed++;
}
__attribute__((visibility("default")))
void exit_scope_plain_callback(void) {
    context->plain_calls++;
    context->order = context->order * 10 + 2;
}
__attribute__((destructor))
static void provider_destructor(void) {
    if (!context) return;
    context->provider_destroyed++;
    context->order = context->order * 10 + 4;
}
#else
#include <pthread.h>
#include <dlfcn.h>
#include <errno.h>
#include <string.h>
static struct exit_scope_probe probe;
static void *home_handle, *home_identity, *provider;
static int (*plain)(void (*)(void));
static void (*callback)(void *), (*plain_callback)(void);
static unsigned manual, noop_calls, output[96], used;
static unsigned trigger_ready, trigger_release, trigger_calls, ignored, ignored_admitted;
static int trigger_status;
static void emit(unsigned value) {
    if (used == sizeof(output) / sizeof(*output)) _Exit(5);
    output[used++] = value;
}
static void noop(void) { noop_calls++; }
static void *drain(void *unused) {
    (void)unused;
    if (manual) { __cxa_finalize(manual == 2 ? NULL : home_identity); return NULL; }
    return (void *)(uintptr_t)(unsigned)dlclose(home_handle);
}
static int prepare(void) {
    memset(&probe, 0, sizeof(probe));
    probe.nested_status = -99;
    home_handle = dlopen("/tmp/exit-scope-home.so.wasm", RTLD_NOW | RTLD_LOCAL);
    provider = dlopen("/tmp/exit-scope-provider.so.wasm", RTLD_NOW | RTLD_LOCAL);
    void (*setup_home)(struct exit_scope_probe *) = (void (*)(struct exit_scope_probe *))dlsym(home_handle, "exit_scope_setup");
    void (*setup_provider)(struct exit_scope_probe *) = (void (*)(struct exit_scope_probe *))dlsym(provider, "exit_scope_setup");
    void *(*identity)(void) = (void *(*)(void))dlsym(home_handle, "exit_scope_home");
    probe.again = (int (*)(void (*)(void *), void *))dlsym(home_handle, "exit_scope_cxx");
    plain = (int (*)(void (*)(void)))dlsym(home_handle, "exit_scope_plain");
    callback = (void (*)(void *))dlsym(provider, "exit_scope_callback");
    plain_callback = (void (*)(void))dlsym(provider, "exit_scope_plain_callback");
    if (!home_handle || !provider || !setup_home || !setup_provider || !identity ||
            !probe.again || !plain || !callback || !plain_callback) return 2;
    setup_home(&probe); setup_provider(&probe); home_identity = identity(); probe.home = home_identity;
    return 0;
}
static unsigned drain_full_pool(void) {
    unsigned admitted = 0;
    while (admitted < 2048 && !atexit(noop)) admitted++;
    unsigned error = errno;
    __cxa_finalize(NULL);
    return admitted == 1024 && error == ENOMEM && noop_calls == 1024;
}
static void ignore(void *unused) { (void)unused; ignored++; }
static void trigger(void) {
    trigger_calls++;
    __atomic_store_n(&trigger_ready, 1, __ATOMIC_RELEASE);
    while (!__atomic_load_n(&trigger_release, __ATOMIC_ACQUIRE)) usleep(1000);
    trigger_status = probe.again(callback, &probe);
}
static void *close_peer(void *unused) {
    (void)unused;
    for (unsigned i = 0; i < 10000; i++) {
        if (!dlclose(home_handle)) return NULL;
        usleep(1000);
    }
    _Exit(6);
}
static int overlap(void) {
    if (prepare()) return 2;
    emit(plain(plain_callback)); emit(probe.again(callback, &probe)); emit(atexit(trigger));
    manual = 2;
    pthread_t dispatch, closer;
    emit(pthread_create(&dispatch, NULL, drain, NULL));
    while (!__atomic_load_n(&trigger_ready, __ATOMIC_ACQUIRE)) usleep(1000);
    emit(pthread_create(&closer, NULL, close_peer, NULL));
    int registered = 0;
    for (unsigned i = 0; i < 10000; i++) {
        registered = probe.again(ignore, NULL);
        if (registered) break;
        ignored_admitted++;
        usleep(1000);
    }
    emit(registered); emit(errno);
    __atomic_store_n(&trigger_release, 1, __ATOMIC_RELEASE);
    for (unsigned i = 0; !__atomic_load_n(&probe.ready, __ATOMIC_ACQUIRE); i++) {
        if (i == 10000) _Exit(7);
        usleep(1000);
    }
    emit(trigger_status); emit(probe.nested_status); emit(probe.cxx_calls); emit(probe.completed);
    emit(probe.home_destroyed); emit(probe.provider_destroyed);
    __atomic_store_n(&probe.release, 1, __ATOMIC_RELEASE);
    void *result = NULL;
    emit(pthread_join(dispatch, &result)); emit((unsigned)(uintptr_t)result);
    emit(pthread_join(closer, &result)); emit((unsigned)(uintptr_t)result);
    emit(probe.cxx_calls); emit(probe.plain_calls); emit(probe.completed);
    emit(probe.home_destroyed); emit(probe.provider_destroyed); emit(probe.order);
    emit(dlclose(provider)); emit(dlsym(home_handle, "exit_scope_home") != NULL);
    /* Poll frequency varies by scheduler; retain its completion relation. */
    emit(ignored_admitted == ignored); emit(trigger_calls); emit(drain_full_pool());
    return write(1, output, used * sizeof(*output)) == (ssize_t)(used * sizeof(*output)) ? 0 : 4;
}
static int isolated(void) {
    /* Each registration kind must independently retain a foreign provider;
     * combining both could hide one missing lease behind the other. */
    for (unsigned cxx = 0; cxx < 2; cxx++) {
        if (prepare()) return 2;
        errno = 77;
        emit(cxx ? probe.again(callback, &probe) : plain(plain_callback)); emit(errno);
        emit(dlclose(provider)); emit(errno); emit(probe.provider_destroyed);
        probe.release = 1;
        emit(dlclose(home_handle));
        emit(probe.cxx_calls); emit(probe.plain_calls); emit(probe.completed);
        emit(probe.home_destroyed); emit(probe.provider_destroyed); emit(probe.order);
        emit(dlclose(provider)); emit(probe.provider_destroyed); emit(probe.order);
        emit(dlsym(home_handle, "exit_scope_home") != NULL);
    }
    emit(drain_full_pool());
    return write(1, output, used * sizeof(*output)) == (ssize_t)(used * sizeof(*output)) ? 0 : 4;
}
static pthread_key_t termination_key;
static unsigned cleanup_calls, tls_calls, key_calls, cleanup_value;
extern int __cxa_thread_atexit_impl(void (*)(void *), void *, void *);
static void exit_cleanup(void *argument) {
    cleanup_value = *(unsigned *)argument;
    cleanup_calls++;
    probe.order = probe.order * 10 + 5;
    /* The abandoned dispatch must not prevent a cleanup from draining the
     * untouched registrations, nor permit either claimed callback to repeat. */
    __cxa_finalize(home_identity);
}
static void exit_tls(void *argument) {
    (void)argument; tls_calls++;
    probe.order = probe.order * 10 + 6;
}
static void exit_key(void *argument) {
    (void)argument; key_calls++;
    probe.order = probe.order * 10 + 7;
}
static void *terminate_dispatch(void *extras) {
    if (!extras) { __cxa_finalize(home_identity); return (void *)99; }
    unsigned token = 0x51;
    if (pthread_setspecific(termination_key, &probe) ||
            __cxa_thread_atexit_impl(exit_tls, &probe, &__dso_handle)) _Exit(8);
    pthread_cleanup_push(exit_cleanup, &token);
    __cxa_finalize(home_identity);
    pthread_cleanup_pop(0);
    return (void *)99;
}
static int termination(void) {
    for (unsigned mode = 0; mode <= 2; mode++) {
        if (prepare()) return 2;
        probe.termination_mode = mode == 2 ? 2 : 1;
        cleanup_calls = tls_calls = key_calls = cleanup_value = 0;
        emit(mode ? pthread_key_create(&termination_key, exit_key) : 0);
        emit(plain(plain_callback)); emit(probe.again(callback, &probe));
        pthread_t thread;
        emit(pthread_create(&thread, NULL, terminate_dispatch, (void *)(uintptr_t)mode));
        for (unsigned i = 0; !__atomic_load_n(&probe.ready, __ATOMIC_ACQUIRE); i++) {
            if (i == 10000) _Exit(9);
            usleep(1000);
        }
        emit(probe.cxx_calls); emit(probe.completed);
        emit(dlclose(home_handle)); emit(dlclose(provider)); emit(cleanup_calls);
        if (mode != 2) { __atomic_store_n(&probe.release, 1, __ATOMIC_RELEASE); emit(0); }
        else emit(pthread_cancel(thread));
        void *result = NULL;
        emit(pthread_join(thread, &result)); emit((unsigned)(uintptr_t)result);
        emit(probe.cxx_calls); emit(probe.plain_calls); emit(probe.completed);
        emit(probe.home_destroyed); emit(probe.provider_destroyed);
        emit(cleanup_calls); emit(tls_calls); emit(key_calls); emit(cleanup_value); emit(probe.order);
        __cxa_finalize(home_identity);
        emit(mode ? pthread_key_delete(termination_key) : 0); emit(dlclose(home_handle)); emit(dlclose(provider));
        emit(probe.home_destroyed); emit(probe.provider_destroyed); emit(probe.order);
        emit(dlsym(home_handle, "exit_scope_home") != NULL);
    }
    emit(drain_full_pool());
    return write(1, output, used * sizeof(*output)) == (ssize_t)(used * sizeof(*output)) ? 0 : 4;
}
int main(int argc, char **argv) {
    if (argc > 1 && !strcmp(argv[1], "termination")) return termination();
    if (argc > 1 && !strcmp(argv[1], "isolated")) return isolated();
    if (argc > 1) return overlap();
    for (unsigned mode = 0; mode < 2; mode++) {
        if (prepare()) return 2;
        manual = mode == 0;
        errno = 77;
        emit(plain(plain_callback)); emit(probe.again(callback, &probe)); emit(errno);
        emit(dlclose(provider)); emit(probe.provider_destroyed);
        pthread_t thread;
        emit(pthread_create(&thread, NULL, drain, NULL));
        for (unsigned i = 0; !__atomic_load_n(&probe.ready, __ATOMIC_ACQUIRE); i++) {
            if (i == 10000) _Exit(3);
            usleep(1000);
        }
        emit(dlclose(home_handle)); emit(dlclose(provider)); emit(probe.completed);
        emit(probe.home_destroyed); emit(probe.provider_destroyed); emit(probe.nested_status);
        if (!manual) {
            emit(probe.again(callback, &probe)); emit(errno);
        } else { emit(0); emit(0); }
        __atomic_store_n(&probe.release, 1, __ATOMIC_RELEASE);
        void *result = NULL;
        emit(pthread_join(thread, &result)); emit((unsigned)(uintptr_t)result);
        emit(probe.cxx_calls); emit(probe.plain_calls); emit(probe.completed);
        if (manual) emit(dlclose(home_handle)); else emit(0);
        emit(dlclose(provider)); emit(probe.home_destroyed); emit(probe.provider_destroyed);
        emit(probe.order);
        emit(dlsym(home_handle, "exit_scope_home") != NULL);
    }
    /* One final word records full capacity and execution, after both homes
     * and code providers have closed and a rejected registrar has unwound. */
    emit(drain_full_pool());
    return write(1, output, used * sizeof(*output)) == (ssize_t)(used * sizeof(*output)) ? 0 : 4;
}
#endif
