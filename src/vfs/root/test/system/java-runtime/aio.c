/* Engine-owned asynchronous I/O observations; expected words live in WAST. */
#include <aio.h>
#include <pthread.h>
#include <semaphore.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <errno.h>

static uint32_t observations[512], used;
static void emit(int value) { observations[used++] = value; }
static void control(struct aiocb *request, int fd, void *bytes, size_t count) {
    memset(request, 0, sizeof(*request));
    request->aio_fildes = fd; request->aio_buf = bytes; request->aio_nbytes = count;
    request->aio_sigevent.sigev_notify = SIGEV_NONE;
}
static int wait_one(struct aiocb *request) {
    const struct aiocb *list[] = {NULL, request, request};
    return aio_suspend(list, 3, NULL);
}
#ifdef WASTE_SHARED_MEMORY_V1
static sem_t ready;
static struct aiocb pending;
static char delivered;
static unsigned mode, cleaned, returned, caught_count;
static int call_result, call_error;
static void cleanup(void *unused) { (void)unused; cleaned++; }
static void caught(int number) { (void)number; caught_count++; }
static void *waiter(void *unused) {
    (void)unused;
    pthread_cleanup_push(cleanup, NULL);
    if (mode == 2) pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, NULL);
    if (mode == 1 || mode == 8) pthread_cancel(pthread_self());
    if (sem_post(&ready)) _Exit(70);
    struct timespec interval = {.tv_nsec = 1000000};
    errno = 77;
    if (mode >= 6) {
        struct aiocb *list[] = {NULL, &pending};
        call_result = lio_listio(LIO_WAIT, list, 2, NULL);
    } else {
        const struct aiocb *list[] = {&pending, NULL};
        call_result = aio_suspend(list, 2, mode == 4 ? &interval : NULL);
    }
    call_error = errno; returned++;
    if (mode == 2) { pthread_setcancelstate(PTHREAD_CANCEL_ENABLE, NULL); pthread_testcancel(); }
    pthread_cleanup_pop(0);
    return (void *)55;
}
static void waits(unsigned selected) {
    mode = selected; cleaned = returned = caught_count = 0; delivered = 0;
    int descriptors[2];
    if (pipe(descriptors) || sem_init(&ready, 0, 0)) _Exit(71);
    control(&pending, descriptors[0], &delivered, 1);
    pending.aio_offset = -123; /* Nonseekable AIO ignores even a negative offset. */
    pending.aio_lio_opcode = LIO_READ;
    if (mode < 6 && aio_read(&pending)) _Exit(72);
    pthread_t thread;
    emit(!pthread_create(&thread, NULL, waiter, NULL));
    if (sem_wait(&ready)) _Exit(73);
    if (mode != 1 && mode != 8) usleep(2000);
    if (mode == 0 || mode == 2 || mode == 3 || mode == 6) emit(!pthread_cancel(thread));
    else if (mode == 5) emit(!pthread_kill(thread, SIGUSR1));
    else emit(1);
    if (mode == 2 || mode == 3 || mode == 7) { if (write(descriptors[1], "b", 1) != 1) _Exit(74); }
    void *result = NULL;
    emit(!pthread_join(thread, &result));
    int canceled = mode < 4 || mode == 6 || mode == 8;
    emit(result == (canceled ? PTHREAD_CANCELED : (void *)55));
    emit(cleaned == (unsigned)canceled);
    emit(returned == (unsigned)(mode == 2 || mode == 4 || mode == 5 || mode == 7));
    emit(mode != 4 || (call_result == -1 && call_error == EAGAIN));
    emit(mode != 5 || (call_result == -1 && call_error == EINTR));
    emit((mode != 2 && mode != 7) || call_result == 0);
    emit(caught_count == (unsigned)(mode == 5));
    if (mode == 8) {
        errno = 0; emit(aio_error(&pending) == -1 && errno == EINVAL);
        emit(1); emit(1);
    } else if (mode == 4 || mode == 5) {
        emit(aio_cancel(descriptors[0], &pending) == AIO_CANCELED);
        emit(aio_error(&pending) == ECANCELED);
        errno = 0; emit(aio_return(&pending) == -1 && errno == ECANCELED);
    } else {
        if (mode == 0 || mode == 1 || mode == 6) { if (write(descriptors[1], "a", 1) != 1) _Exit(75); }
        emit(!wait_one(&pending));
        emit(aio_error(&pending) == 0 && delivered == (mode == 0 || mode == 1 || mode == 6 ? 'a' : 'b'));
        emit(aio_return(&pending) == 1);
    }
    emit(!close(descriptors[0]) && !close(descriptors[1]) && !sem_destroy(&ready));
}
#endif
int main(int argc, char **argv) {
    if (argc == 3 && !strcmp(argv[1], "exec")) {
        uintptr_t key = (uintptr_t)strtoul(argv[2], NULL, 10);
        errno = 0;
        return aio_error((const struct aiocb *)key) == -1 && errno == EINVAL ? 0 : 80;
    }
    int fd = open("/tmp/aio-data", O_CREAT | O_TRUNC | O_RDWR, 0600);
    char bytes[16] = {0};
    struct aiocb request, sync;
    emit(fd >= 0 && write(fd, "abcdef", 6) == 6 && lseek(fd, 3, SEEK_SET) == 3);
    emit(sysconf(_SC_AIO_MAX) == 64 && sysconf(_SC_AIO_LISTIO_MAX) == 64 && sysconf(_SC_AIO_PRIO_DELTA_MAX) == 0);
    control(&request, fd, bytes, 8); request.aio_offset = 2;
    errno = 77; emit(!aio_read(&request) && errno == 77);
    errno = 0; emit(aio_read(&request) == -1 && errno == EBUSY);
    emit(!wait_one(&request) && !aio_error(&request) && !memcmp(bytes, "cdef", 4));
    emit(aio_return(&request) == 4 && lseek(fd, 0, SEEK_CUR) == 3);
    errno = 0; emit(aio_return(&request) == -1 && errno == EINVAL);
    errno = 0; emit(aio_error(&request) == -1 && errno == EINVAL);
    control(&request, fd, "XYZ", 3); request.aio_offset = 1;
    emit(!aio_write(&request));
    control(&sync, fd, NULL, 0);
    emit(!aio_fsync(O_SYNC, &sync) && !wait_one(&sync) && !aio_error(&sync));
    emit(aio_return(&sync) == 0 && aio_return(&request) == 3);
    emit(pread(fd, bytes, 6, 0) == 6 && !memcmp(bytes, "aXYZef", 6) && lseek(fd, 0, SEEK_CUR) == 3);
    control(&request, fd, bytes, 1); request.aio_offset = -1;
    errno = 0; emit(aio_read(&request) == -1 && errno == EINVAL);
    request.aio_offset = (off_t)(UINT64_C(1) << 33);
    emit(sizeof(off_t) == 4 || (!aio_read(&request) && !wait_one(&request) && aio_return(&request) == 0));
    control(&request, fd, bytes, 1); request.aio_reqprio = 1;
    errno = 0; emit(aio_read(&request) == -1 && errno == EINVAL);
    request.aio_reqprio = 0; request.aio_sigevent.sigev_notify = SIGEV_THREAD;
    errno = 0; emit(aio_read(&request) == -1 && errno == ENOTSUP);
    request.aio_sigevent.sigev_notify = SIGEV_NONE; request.aio_nbytes = 1048577;
    errno = 0; emit(aio_read(&request) == -1 && errno == EINVAL);
    control(&request, fd, (void *)(uintptr_t)(UINT32_MAX - 1), 4);
    errno = 0; emit(aio_write(&request) == -1 && errno == EFAULT);
    errno = 0; emit(aio_fsync(0, &request) == -1 && errno == EINVAL);
    const struct aiocb *empty[] = {NULL, NULL};
    emit(!aio_suspend(empty, 2, NULL));
    errno = 0; emit(aio_suspend(empty, 65, NULL) == -1 && errno == EINVAL);
    int pipefd[2]; emit(!pipe(pipefd));
    control(&request, pipefd[0], bytes, 1);
    emit(!aio_read(&request) && aio_error(&request) == EINPROGRESS);
    struct timespec zero = {0}, invalid = {.tv_nsec = 1000000000};
    const struct aiocb *list[] = {&request};
    errno = 0; emit(aio_suspend(list, 1, &zero) == -1 && errno == EAGAIN);
    errno = 0; emit(aio_suspend(list, 1, &invalid) == -1 && errno == EINVAL);
    emit(aio_cancel(pipefd[0], &request) == AIO_CANCELED && aio_error(&request) == ECANCELED);
    emit(aio_cancel(pipefd[0], &request) == AIO_ALLDONE);
    errno = 0; emit(aio_return(&request) == -1 && errno == ECANCELED);
    control(&request, pipefd[0], (void *)(uintptr_t)(UINT32_MAX - 1), 1);
    emit(!aio_read(&request) && write(pipefd[1], "f", 1) == 1 && !wait_one(&request));
    emit(aio_error(&request) == EFAULT);
    errno = 0; emit(aio_return(&request) == -1 && errno == EFAULT);
    emit(read(pipefd[0], bytes, 1) == 1 && bytes[0] == 'f');
    control(&request, pipefd[0], bytes, 1);
    emit(!aio_read(&request));
    int old = pipefd[0];
    emit(!close(old) && open("/dev/null", O_RDONLY) == old && write(pipefd[1], "p", 1) == 1);
    emit(!wait_one(&request) && !aio_error(&request) && aio_return(&request) == 1 && bytes[0] == 'p');
    emit(!close(old) && !close(pipefd[1]));
    struct aiocb writes[2], nop;
    control(&writes[0], fd, "1", 1); control(&writes[1], fd, "2", 1); memset(&nop, 0, sizeof(nop));
    writes[0].aio_lio_opcode = writes[1].aio_lio_opcode = LIO_WRITE; writes[1].aio_offset = 1; nop.aio_lio_opcode = LIO_NOP;
    struct aiocb *batch[] = {&writes[0], NULL, &nop, &writes[1]};
    emit(!lio_listio(LIO_WAIT, batch, 4, NULL));
    emit(!aio_error(&writes[0]) && !aio_error(&writes[1]) && aio_return(&writes[0]) == 1 && aio_return(&writes[1]) == 1);
    emit(pread(fd, bytes, 2, 0) == 2 && bytes[0] == '1' && bytes[1] == '2');
    emit(!pipe(pipefd));
    struct aiocb outstanding[65]; char output[65] = {0}; unsigned submitted = 0;
    while (submitted < 65) {
        control(&outstanding[submitted], pipefd[0], output + submitted, 1);
        if (aio_read(&outstanding[submitted])) break;
        submitted++;
    }
    emit(submitted == 64 && errno == EAGAIN);
    emit(aio_cancel(pipefd[0], NULL) == AIO_CANCELED);
    unsigned retired = 0;
    for (unsigned i = 0; i < submitted; i++) if (aio_error(&outstanding[i]) == ECANCELED && aio_return(&outstanding[i]) == -1) retired++;
    emit(retired == 64 && !close(pipefd[0]) && !close(pipefd[1]));
    emit(!pipe(pipefd)); control(&request, pipefd[0], bytes, 1); bytes[0] = 0;
    emit(!aio_read(&request));
    pid_t child = fork();
    if (!child) {
        errno = 0;
        _Exit(aio_error(&request) == -1 && errno == EINVAL && !bytes[0] && write(pipefd[1], "c", 1) == 1 ? 0 : 81);
    }
    int status = -1;
    emit(child > 0 && waitpid(child, &status, 0) == child && !status);
    emit(!wait_one(&request) && aio_return(&request) == 1 && bytes[0] == 'c');
    child = fork();
    if (!child) {
        control(&request, pipefd[0], bytes, 1);
        if (aio_read(&request)) _Exit(82);
        char number[24]; snprintf(number, sizeof(number), "%u", (unsigned)(uintptr_t)&request);
        char *arguments[] = {"/tmp/aio.wasm", "exec", number, NULL};
        execv("/missing-aio-exec", arguments);
        if (errno != ENOENT || aio_error(&request) != EINPROGRESS) _Exit(83);
        execv(arguments[0], arguments); _Exit(84);
    }
    status = -1; emit(child > 0 && waitpid(child, &status, 0) == child && !status);
    emit(!close(pipefd[0]) && !close(pipefd[1]) && !close(fd));
#ifdef WASTE_SHARED_MEMORY_V1
    struct sigaction action = {0}; action.sa_handler = caught; action.sa_flags = SA_RESTART;
    emit(!sigaction(SIGUSR1, &action, NULL));
    for (unsigned i = 0; i < 9; i++) waits(i);
#endif
    return write(1, observations, used * 4) == (ssize_t)(used * 4) ? 0 : 85;
}
