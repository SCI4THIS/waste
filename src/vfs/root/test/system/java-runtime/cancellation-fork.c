/* Fork preserves the calling thread's cancellation context, not its peers'. */
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/wait.h>
#include <errno.h>

extern int __cxa_thread_atexit_impl(void (*)(void *), void *, void *);
extern void __cxa_finalize(void *);
extern char __dso_handle;
enum { STATE, PENDING, PREPARE, FINALIZER, PEER, CASES };
enum { BEFORE, TID, HANDLER, SURVIVED, CLEANUP_STATE, REQUEST, ORDER, TLS, KEY, PID, WORDS };
typedef struct {
    int pipe[2], parent_pid;
    pthread_t tid;
    unsigned child, token, report[WORDS];
} context;
static unsigned mode, prepare_state, parent_handler_state, child_handler_state;
static unsigned parent_after, parent_survived, cleanup_count, cleanup_state;
static unsigned order, tls_count, key_count, cleanup_token, wait_ok, child_status, io_errors;
static unsigned child_report[WORDS], output[192], used, noop_calls;
static pthread_key_t key;

static void emit(unsigned value) {
    if (used == sizeof(output) / sizeof(*output)) _Exit(5);
    output[used++] = value;
}
static int state(int restore) {
    int old = -1;
    if (pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, &old)) _Exit(6);
    if (restore && pthread_setcancelstate(old, NULL)) _Exit(7);
    return old;
}
static void prepare(void) { prepare_state = (unsigned)state(mode != PREPARE); }
static void parent(void) { parent_handler_state = (unsigned)state(1); }
static void child(void) { child_handler_state = (unsigned)state(1); }
static int read_exact(int fd, void *buffer, size_t size) {
    unsigned char *to = buffer;
    while (size) {
        ssize_t count = read(fd, to, size);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0 || (size_t)count > size) return -1;
        to += count; size -= (size_t)count;
    }
    return 0;
}
static void send(context *ctx) {
    ctx->report[ORDER] = order;
    ctx->report[TLS] = tls_count;
    ctx->report[KEY] = key_count;
    if (write(ctx->pipe[1], ctx->report, sizeof(ctx->report)) != (ssize_t)sizeof(ctx->report)) _Exit(8);
    close(ctx->pipe[1]);
}
static void describe(context *ctx, int restore) {
    ctx->report[BEFORE] = (unsigned)state(restore);
    ctx->report[TID] = pthread_equal(pthread_self(), ctx->tid);
    ctx->report[HANDLER] = child_handler_state;
    ctx->report[PID] = getpid() != ctx->parent_pid;
}
static void collect(context *ctx, pid_t pid) {
    close(ctx->pipe[1]);
    if (read_exact(ctx->pipe[0], child_report, sizeof(child_report))) _Exit(9);
    close(ctx->pipe[0]);
    int status = -1;
    wait_ok = waitpid(pid, &status, 0) == pid;
    child_status = (unsigned)status;
}
static void cleanup(void *argument) {
    context *ctx = argument;
    unsigned old = (unsigned)state(0);
    order = order * 10 + 1;
    if (ctx->child) {
        ctx->report[CLEANUP_STATE] = old;
        send(ctx);
        _Exit(0);
    }
    cleanup_count++; cleanup_state = old; cleanup_token = ctx->token;
    if (mode != FINALIZER) return;
    ctx->report[CLEANUP_STATE] = old;
    pid_t pid = fork();
    if (pid < 0) _Exit(10);
    if (!pid) {
        ctx->child = 1;
        close(ctx->pipe[0]);
        describe(ctx, 0);
        ctx->report[REQUEST] = (unsigned)pthread_cancel(pthread_self());
        usleep(1000);
        pthread_testcancel();
        ctx->report[SURVIVED] = 1;
        return;
    }
    collect(ctx, pid);
    parent_after = (unsigned)state(0);
    io_errors |= (unsigned)pthread_cancel(pthread_self());
    pthread_testcancel();
    parent_survived = 1;
}
static void tls(void *argument) {
    (void)argument; tls_count++; order = order * 10 + 2;
}
static void key_destructor(void *argument) {
    context *ctx = argument;
    key_count++; order = order * 10 + 3;
    if (ctx->child) send(ctx);
}
static void *worker(void *unused) {
    (void)unused;
    context ctx = {.parent_pid = getpid(), .tid = pthread_self(), .token = 81};
    ctx.report[CLEANUP_STATE] = UINT32_MAX;
    ctx.report[REQUEST] = 77;
    if (pipe(ctx.pipe)) _Exit(11);
    if (mode == STATE || mode == PENDING)
        if (pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, NULL)) _Exit(12);
    if (mode == PENDING && pthread_cancel(pthread_self())) _Exit(13);
    pthread_cleanup_push(cleanup, &ctx);
    if (mode == FINALIZER) {
        if (pthread_setspecific(key, &ctx) || __cxa_thread_atexit_impl(tls, &ctx, &__dso_handle) ||
                pthread_cancel(pthread_self())) _Exit(14);
        pthread_testcancel();
        _Exit(15);
    }
    pid_t pid = fork();
    if (pid < 0) _Exit(16);
    if (!pid) {
        ctx.child = 1;
        close(ctx.pipe[0]);
        describe(&ctx, 1);
        if (pthread_setcancelstate(PTHREAD_CANCEL_ENABLE, NULL)) _Exit(17);
        pthread_testcancel();
        ctx.report[SURVIVED] = 1;
        if (pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, NULL)) _Exit(18);
        ctx.report[REQUEST] = (unsigned)pthread_cancel(pthread_self());
        send(&ctx);
        _Exit(0);
    }
    collect(&ctx, pid);
    parent_after = (unsigned)state(0);
    if (pthread_setcancelstate(PTHREAD_CANCEL_ENABLE, NULL)) _Exit(19);
    pthread_testcancel();
    parent_survived = 1;
    pthread_cleanup_pop(0);
    return (void *)71;
}
static void noop(void) { noop_calls++; }
int main(void) {
    emit(pthread_atfork(prepare, parent, child));
    int parent_pid = getpid();
    for (mode = 0; mode < CASES; mode++) {
        prepare_state = parent_handler_state = child_handler_state = 77;
        parent_after = parent_survived = cleanup_count = order = tls_count = key_count = cleanup_token = 0;
        cleanup_state = UINT32_MAX; wait_ok = child_status = io_errors = 0;
        memset(child_report, 0, sizeof(child_report));
        if (mode == PEER) {
            if (pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, NULL) || pthread_cancel(pthread_self())) return 20;
        }
        emit(mode == FINALIZER ? pthread_key_create(&key, key_destructor) : 0);
        pthread_t thread;
        emit(pthread_create(&thread, NULL, worker, NULL));
        void *result = NULL;
        emit(pthread_join(thread, &result)); emit((unsigned)(uintptr_t)result);
        emit(prepare_state); emit(parent_handler_state); emit(parent_after); emit(parent_survived);
        emit(cleanup_count); emit(cleanup_state); emit(order); emit(tls_count); emit(key_count); emit(cleanup_token);
        emit(wait_ok); emit(child_status); emit(io_errors); emit((unsigned)state(1)); emit(getpid() == parent_pid);
        for (unsigned i = 0; i < WORDS; i++) emit(child_report[i]);
        emit(mode == FINALIZER ? pthread_key_delete(key) : 0);
    }
    unsigned admitted = 0;
    while (admitted < 2048 && !atexit(noop)) admitted++;
    unsigned error = errno;
    __cxa_finalize(NULL);
    emit(admitted); emit(error); emit(noop_calls);
    emit(atexit(noop)); __cxa_finalize(NULL); emit(noop_calls);
    return write(1, output, used * sizeof(*output)) == (ssize_t)(used * sizeof(*output)) ? 0 : 21;
}
