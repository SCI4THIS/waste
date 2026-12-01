/* A staged provider queues cancellation at the exact post-commit boundary.
 * The caller must either own success or observe a rolled-back operation. */
#include <pthread.h>
#include <semaphore.h>
#include <sched.h>
#include <dlfcn.h>
#include <stdint.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/wait.h>

typedef unsigned (*configure_fn)(unsigned);
static configure_fn configure;
static sem_t semaphore;
static pthread_t target;
static pthread_key_t key;
static volatile uint32_t ready, release_target;
static unsigned mode, returned, owned, cleanup_calls, key_calls, order, intact, disabled;
static int operation_status, pipes[2], io_fd, sig_out;
static char io_byte;
static pid_t wait_child;
static siginfo_t sig_info;
static void *target_result;
static uint32_t output[256], used;
static void emit(int value) { output[used++] = !!value; }
typedef struct { uint32_t canary[16]; } cleanup_argument;
static void cleanup(void *pointer) {
    cleanup_argument *argument = pointer;
    cleanup_calls++; order = order * 10 + 1;
    intact = 1;
    for (unsigned i = 0; i < 16; i++) intact &= argument->canary[i] == UINT32_C(0xa7000000) + i;
    int old = -1;
    disabled = !pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, &old) && old == PTHREAD_CANCEL_DISABLE;
    if (owned && mode < 5 && sem_post(&semaphore)) _Exit(91);
    if (owned && mode >= 6 && mode <= 8 && close(operation_status)) _Exit(97);
    if (owned && mode == 13) {
        struct flock unlock = {.l_type = F_UNLCK, .l_whence = SEEK_SET};
        if (fcntl(io_fd, F_SETLK, &unlock)) _Exit(99);
    }
}
static void destroy_key(void *value) { if (value) { key_calls++; order = order * 10 + 2; } }
static void *target_worker(void *unused) {
    (void)unused;
    while (!__atomic_load_n(&release_target, __ATOMIC_ACQUIRE)) sched_yield();
    return (void *)77;
}
static void *worker(void *unused) {
    (void)unused;
    cleanup_argument argument;
    for (unsigned i = 0; i < 16; i++) argument.canary[i] = UINT32_C(0xa7000000) + i;
    if (pthread_setspecific(key, &argument)) _Exit(92);
    pthread_cleanup_push(cleanup, &argument);
    __atomic_store_n(&ready, 1, __ATOMIC_RELEASE);
    struct timespec deadline = {INT64_C(0x100000000), 0}, zero = {0, 0};
    struct flock lock = {.l_type = F_WRLCK, .l_whence = SEEK_SET};
    sigset_t set; sigemptyset(&set); sigaddset(&set, SIGUSR2);
    if (mode == 5) operation_status = pthread_join(target, &target_result);
    else if (mode == 6) operation_status = open("/tmp/cancellation-handoff-file", O_CREAT | O_RDWR, 0600);
    else if (mode == 7) operation_status = openat(AT_FDCWD, "/tmp/cancellation-handoff-file", O_CREAT | O_RDWR, 0600);
    else if (mode == 8) operation_status = creat("/tmp/cancellation-handoff-file", 0600);
    else if (mode == 9) operation_status = (int)read(pipes[0], &io_byte, 1);
    else if (mode == 10) operation_status = (int)write(pipes[1], "w", 1);
    else if (mode == 11) operation_status = (int)pread(io_fd, &io_byte, 1, 1);
    else if (mode == 12) operation_status = (int)pwrite(io_fd, "Z", 1, 1);
    else if (mode == 13) operation_status = fcntl(io_fd, F_SETLKW, &lock);
    else if (mode == 14) operation_status = (int)waitpid(wait_child, NULL, 0);
    else if (mode == 15) {
        if (pthread_kill(pthread_self(), SIGUSR2)) _Exit(100);
        operation_status = sigwait(&set, &sig_out);
    } else if (mode == 16) {
        if (pthread_kill(pthread_self(), SIGUSR2)) _Exit(101);
        operation_status = sigtimedwait(&set, &sig_info, &zero);
    } else if (mode == 2 || mode == 4) operation_status = sem_timedwait(&semaphore, &deadline);
    else operation_status = sem_wait(&semaphore);
    if (mode >= 6 && mode <= 8) owned = operation_status >= 0;
    else if (mode == 9) owned = operation_status == 1 && io_byte == 'z';
    else if (mode == 10 || mode == 12) owned = operation_status == 1;
    else if (mode == 11) owned = operation_status == 1 && io_byte == 'q';
    else if (mode == 13) owned = operation_status == 0;
    else if (mode == 14) owned = operation_status == wait_child;
    else if (mode == 15) owned = operation_status == 0 && sig_out == SIGUSR2;
    else if (mode == 16) owned = operation_status == SIGUSR2 && sig_info.si_signo == SIGUSR2;
    else owned = operation_status == 0;
    returned = 1;
    pthread_testcancel();
    pthread_cleanup_pop(0);
    return (void *)88;
}
int main(void) {
    sigset_t blocked; sigemptyset(&blocked); sigaddset(&blocked, SIGUSR2);
    if (pthread_sigmask(SIG_BLOCK, &blocked, NULL)) return 102;
    configure = (configure_fn)dlsym(RTLD_DEFAULT, "__waste_test_cancel_configure");
    if (!configure || pthread_key_create(&key, destroy_key)) return 90;
    for (mode = 1; mode <= 16; mode++) {
        ready = release_target = returned = owned = cleanup_calls = key_calls = order = intact = disabled = 0;
        operation_status = -99; target_result = NULL; io_byte = 0; sig_out = 0;
        sig_info = (siginfo_t){0}; pipes[0] = pipes[1] = io_fd = -1; wait_child = -1;
        int slow = mode == 3 || mode == 4;
        if (sem_init(&semaphore, 0, !slow)) return 93;
        if (mode == 5 && pthread_create(&target, NULL, target_worker, NULL)) return 94;
        int baseline_fd = open("/tmp/cancellation-handoff-file", O_CREAT | O_RDWR, 0600);
        if (baseline_fd < 0 || close(baseline_fd)) return 98;
        if (mode == 9 || mode == 10) {
            if (pipe(pipes)) return 103;
            if (mode == 9 && (write(pipes[1], "z", 1) != 1 || close(pipes[1]))) return 104;
            if (mode == 9) pipes[1] = -1;
        }
        if (mode >= 11 && mode <= 13) {
            io_fd = open("/tmp/cancellation-handoff-io", O_CREAT | O_TRUNC | O_RDWR, 0600);
            if (io_fd < 0 || write(io_fd, "pq", 2) != 2) return 105;
        }
        if (mode == 14) {
            wait_child = fork();
            if (wait_child < 0) return 106;
            if (!wait_child) _Exit(0);
        }
        /* Test-only kinds: join=1, semaphore=2/3, open=4, openat=5,
         * read=6, write=7, pread=8, pwrite=9, fcntl=10, waitpid=11,
         * sigwait=12, sigtimedwait=13. */
        unsigned kind = mode >= 9 ? (mode - 3) :
            mode >= 6 ? (mode == 7 ? 5 : 4) : mode == 5 ? 1 : slow ? 3 : 2;
        emit(configure(kind) == 0);
        pthread_t thread;
        emit(!pthread_create(&thread, NULL, worker, NULL));
        while (!__atomic_load_n(&ready, __ATOMIC_ACQUIRE)) sched_yield();
        if (slow) {
            /* Public sem_t's private observation proves the slow waiter has
             * enrolled before the peer publishes a token; no timing sleep. */
            while (!(__atomic_load_n(&semaphore._state, __ATOMIC_ACQUIRE) >> 32)) sched_yield();
            if (sem_post(&semaphore)) return 95;
        }
        __atomic_store_n(&release_target, 1, __ATOMIC_RELEASE);
        void *result = NULL;
        emit(!pthread_join(thread, &result) && result == PTHREAD_CANCELED);
        emit(configure(0) == 0); /* The requested boundary actually fired. */
        emit(cleanup_calls == 1 && key_calls == 1 && order == 12);
        emit(intact && disabled);
        int consistent;
        if (mode >= 6 && mode <= 8) {
            int fd = open("/tmp/cancellation-handoff-file", O_RDWR);
            consistent = fd == baseline_fd && (!returned || owned);
            if (fd >= 0) close(fd);
        } else if (mode == 9) {
            char rem = 0; ssize_t n = read(pipes[0], &rem, 1);
            consistent = returned ? (owned && n == 0) : (n == 1 && rem == 'z');
        } else if (mode == 10) {
            close(pipes[1]); pipes[1] = -1;
            char rem = 0; ssize_t n = read(pipes[0], &rem, 1);
            consistent = returned ? (owned && n == 1 && rem == 'w') : (n == 0);
        } else if (mode == 12) {
            char rem = 0; ssize_t n = pread(io_fd, &rem, 1, 1);
            consistent = returned ? (owned && n == 1 && rem == 'Z') : (n == 1 && rem == 'q');
        } else if (mode >= 11 && mode <= 16) {
            consistent = returned && owned;
            if (mode == 14 && !returned) (void)waitpid(wait_child, NULL, WNOHANG);
        } else if (mode == 5) {
            if (returned) consistent = owned && target_result == (void *)77;
            else { void *value = NULL; consistent = !pthread_join(target, &value) && value == (void *)77; }
        } else {
            int value = -1;
            consistent = !sem_getvalue(&semaphore, &value) && value == 1 && (!returned || owned);
        }
        if (pipes[0] >= 0) close(pipes[0]);
        if (pipes[1] >= 0) close(pipes[1]);
        if (io_fd >= 0) close(io_fd);
        emit(consistent);
        emit(!(__atomic_load_n(&semaphore._state, __ATOMIC_ACQUIRE) >> 32));
        emit(!sem_destroy(&semaphore));
    }
    pthread_key_delete(key);
    return write(1, output, used * 4) == (ssize_t)(used * 4) ? 0 : 96;
}
