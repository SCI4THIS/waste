/* A committed thread exit cannot be canceled again during its destructors. */
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>

extern int __cxa_thread_atexit_impl(void (*)(void *), void *, void *);
extern void __cxa_finalize(void *);
extern char __dso_handle;
static pthread_key_t key;
static unsigned mode, body_ready, phase, released[4], completed;
static unsigned cleanup_calls, tls_calls, key_calls, cleanup_token;
static unsigned state_errors, disabled_mask, order, noop_calls;
static unsigned output[96], used;

static void emit(unsigned value) {
    if (used == sizeof(output) / sizeof(*output)) _Exit(5);
    output[used++] = value;
}
static void stage(unsigned value) {
    int old = -1;
    if (pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, &old)) state_errors |= 1;
    if (old == PTHREAD_CANCEL_DISABLE) disabled_mask |= 1u << value;
    else if (old != PTHREAD_CANCEL_ENABLE) state_errors |= 2;
    order = order * 10 + value;
    __atomic_store_n(&phase, value, __ATOMIC_RELEASE);
    while (!__atomic_load_n(&released[value], __ATOMIC_ACQUIRE)) usleep(1000);
    pthread_testcancel();
    completed |= 1u << value;
}
static void cleanup(void *argument) {
    cleanup_calls++;
    cleanup_token = *(unsigned *)argument;
    stage(1);
}
static void tls(void *argument) { (void)argument; tls_calls++; stage(2); }
static void key_destructor(void *argument) { (void)argument; key_calls++; stage(3); }
static void *worker(void *unused) {
    (void)unused;
    if (pthread_setspecific(key, &mode) || __cxa_thread_atexit_impl(tls, &mode, &__dso_handle)) _Exit(6);
    if (!mode) {
        int old = -1;
        if (pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, &old) || old != PTHREAD_CANCEL_ENABLE ||
                pthread_cancel(pthread_self())) state_errors |= 4;
        return (void *)79;
    }
    unsigned token = 81;
    pthread_cleanup_push(cleanup, &token);
    if (mode == 1) pthread_exit((void *)71);
    __atomic_store_n(&body_ready, 1, __ATOMIC_RELEASE);
    for (;;) usleep(1000);
    pthread_cleanup_pop(0);
    return (void *)99;
}
static void wait_for(unsigned *address, unsigned value) {
    for (unsigned i = 0; __atomic_load_n(address, __ATOMIC_ACQUIRE) != value; i++) {
        if (i == 10000) _Exit(7);
        usleep(1000);
    }
}
static void noop(void) { noop_calls++; }
int main(void) {
    for (mode = 0; mode < 3; mode++) {
        body_ready = phase = completed = cleanup_calls = tls_calls = key_calls = 0;
        cleanup_token = state_errors = disabled_mask = order = 0;
        memset(released, 0, sizeof(released));
        emit(pthread_key_create(&key, key_destructor));
        pthread_t thread;
        emit(pthread_create(&thread, NULL, worker, NULL));
        if (mode == 2) { wait_for(&body_ready, 1); emit(pthread_cancel(thread)); }
        else emit(0);
        for (unsigned at = mode ? 1 : 2; at <= 3; at++) {
            wait_for(&phase, at);
            emit(phase); emit(pthread_cancel(thread)); emit(pthread_cancel(thread));
            emit((completed >> at) & 1u);
            __atomic_store_n(&released[at], 1, __ATOMIC_RELEASE);
        }
        void *result = NULL;
        emit(pthread_join(thread, &result)); emit((unsigned)(uintptr_t)result);
        emit(cleanup_calls); emit(tls_calls); emit(key_calls); emit(cleanup_token);
        emit(state_errors); emit(disabled_mask); emit(completed); emit(order);
        emit(pthread_key_delete(key)); emit(pthread_cancel(thread));
    }
    unsigned admitted = 0;
    while (admitted < 2048 && !atexit(noop)) admitted++;
    unsigned error = errno;
    __cxa_finalize(NULL);
    emit(admitted == 1024 && error == ENOMEM && noop_calls == 1024);
    return write(1, output, used * sizeof(*output)) == (ssize_t)(used * sizeof(*output)) ? 0 : 8;
}
