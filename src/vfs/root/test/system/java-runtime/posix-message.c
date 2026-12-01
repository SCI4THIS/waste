/* Public named-queue observations; assertions are in the canonical WAST. */
#include <mqueue.h>
#include <sys/wait.h>
#include <pthread.h>
#include <semaphore.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <errno.h>

static uint32_t observations[512], used;
static void emit(int value) { observations[used++] = value; }
#ifdef WASTE_SHARED_MEMORY_V1
static mqd_t descriptor;
static sem_t ready;
static unsigned selected, cleaned, returned, caught_count;
static int call_result, call_error;
static char received[8];
static void cleanup(void *unused) { (void)unused; cleaned++; }
static void caught(int number) { (void)number; caught_count++; }
static void *operation(void *unused) {
    (void)unused;
    pthread_cleanup_push(cleanup, NULL);
    if (selected == 6 || selected == 7) pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, NULL);
    if (selected == 4 || selected == 5) pthread_cancel(pthread_self());
    struct timespec deadline;
    if (clock_gettime(CLOCK_REALTIME, &deadline)) _Exit(70);
    deadline.tv_nsec += selected == 10 || selected == 11 ? 1000000 : 200000000;
    if (deadline.tv_nsec >= 1000000000) { deadline.tv_sec++; deadline.tv_nsec -= 1000000000; }
    if (sem_post(&ready)) _Exit(71);
    errno = 77;
    if (selected == 2 || selected == 10)
        call_result = mq_timedreceive(descriptor, received, sizeof(received), NULL, &deadline);
    else if (selected == 3 || selected == 11)
        call_result = mq_timedsend(descriptor, "b", 1, 2, &deadline);
    else call_result = selected & 1 ? mq_send(descriptor, "b", 1, 2) :
        (int)mq_receive(descriptor, received, sizeof(received), NULL);
    call_error = errno; returned++;
    if (selected == 6 || selected == 7) {
        pthread_setcancelstate(PTHREAD_CANCEL_ENABLE, NULL);
        pthread_testcancel();
    }
    pthread_cleanup_pop(0);
    return (void *)55;
}
static void waits(unsigned mode) {
    selected = mode; cleaned = returned = caught_count = 0; received[0] = 0;
    struct mq_attr attr = {.mq_maxmsg = 1, .mq_msgsize = 8};
    descriptor = mq_open("/waits", O_CREAT | O_EXCL | O_RDWR, 0600, &attr);
    if (descriptor < 0 || sem_init(&ready, 0, 0)) _Exit(72);
    if ((mode & 1) && mode != 5 && mq_send(descriptor, "a", 1, 1)) _Exit(73);
    pthread_t thread;
    emit(!pthread_create(&thread, NULL, operation, NULL));
    if (sem_wait(&ready)) _Exit(74);
    if (mode != 4 && mode != 5) usleep(2000);
    if (mode == 4 || mode == 5) emit(1);
    else if (mode < 10) emit(!pthread_cancel(thread));
    else if (mode < 12) emit(1);
    else emit(!pthread_kill(thread, SIGUSR1));
    if (mode == 6 || mode == 8) { if (mq_send(descriptor, "b", 1, 2)) _Exit(75); }
    if (mode == 7 || mode == 9) { char discard[8]; if (mq_receive(descriptor, discard, 8, NULL) != 1) _Exit(76); }
    void *result = NULL;
    emit(!pthread_join(thread, &result));
    emit(result == (mode < 10 ? PTHREAD_CANCELED : (void *)55));
    emit(cleaned == (unsigned)(mode < 10));
    emit(returned == (unsigned)(mode == 6 || mode == 7 || mode >= 10));
    emit(mode < 10 || (call_result == -1 && call_error == (mode < 12 ? ETIMEDOUT : EINTR)));
    emit(mode != 6 || (call_result == 1 && received[0] == 'b'));
    emit(mode != 7 || call_result == 0);
    emit(caught_count == (unsigned)(mode >= 12));
    emit(!mq_getattr(descriptor, &attr) && attr.mq_curmsgs ==
        (long)(mode == 1 || mode == 3 || mode == 7 || mode == 8 || mode == 11 || mode == 13));
    emit(!mq_close(descriptor) && !mq_unlink("/waits") && !sem_destroy(&ready));
}
#endif
int main(int argc, char **argv) {
    if (argc == 3 && !strcmp(argv[1], "exec")) {
        struct mq_attr info;
        errno = 0;
        if (mq_getattr(atoi(argv[2]), &info) != -1 || errno != EBADF) return 80;
        mqd_t fresh = mq_open("/public", O_RDWR);
        if (fresh < 0 || mq_send(fresh, "exec", 4, 3) || mq_close(fresh)) return 81;
        return 0;
    }
    struct mq_attr attr = {.mq_maxmsg = 3, .mq_msgsize = 8}, info, old;
    mqd_t queue = mq_open("/public", O_CREAT | O_EXCL | O_RDWR, 0600, &attr);
    emit(queue >= 0);
    emit(!mq_getattr(queue, &info) && info.mq_flags == 0 && info.mq_maxmsg == 3 &&
        info.mq_msgsize == 8 && info.mq_curmsgs == 0);
    mqd_t ignored = mq_open("/public", O_CREAT | O_RDWR, 0600, (void *)(uintptr_t)(UINT32_MAX - 1));
    emit(ignored >= 0 && !mq_close(ignored));
    emit(sysconf(_SC_MQ_PRIO_MAX) == 32768 && sysconf(_SC_MQ_OPEN_MAX) == 64);
    errno = 0; emit(mq_open("/public", O_CREAT | O_EXCL | O_RDWR, 0600, &attr) == -1 && errno == EEXIST);
    errno = 0; emit(mq_open("/absent", O_RDONLY) == -1 && errno == ENOENT);
    errno = 0; emit(mq_open("bad", O_RDONLY) == -1 && errno == EINVAL);
    errno = 0; emit(mq_open("/bad/name", O_RDONLY) == -1 && errno == EACCES);
    errno = 0; emit(mq_open("/bad", O_CREAT | O_RDWR, 0600, &(struct mq_attr){0}) == -1 && errno == EINVAL);
    errno = 0; emit(mq_send(queue, "x", 1, 32768) == -1 && errno == EINVAL);
    errno = 0; emit(mq_send(queue, "123456789", 9, 0) == -1 && errno == EMSGSIZE);
    emit(!mq_send(queue, "a", 1, 1) && !mq_send(queue, "b", 1, 7) && !mq_send(queue, "c", 1, 7));
    attr.mq_flags = O_NONBLOCK;
    emit(!mq_setattr(queue, &attr, &old) && old.mq_flags == 0 && old.mq_curmsgs == 3);
    errno = 0; emit(mq_send(queue, "d", 1, 8) == -1 && errno == EAGAIN);
    char bytes[8]; unsigned priority = 99;
    errno = 0; emit(mq_receive(queue, bytes, 1, &priority) == -1 && errno == EMSGSIZE);
    errno = 0; emit(mq_receive(queue, (void *)(uintptr_t)(UINT32_MAX - 1), 8, &priority) == -1 && errno == EFAULT);
    errno = 0; emit(mq_receive(queue, bytes, 8, (void *)(uintptr_t)(UINT32_MAX - 1)) == -1 && errno == EFAULT);
    emit(!mq_getattr(queue, &info) && info.mq_curmsgs == 3);
    emit(mq_receive(queue, bytes, 8, &priority) == 1 && bytes[0] == 'b' && priority == 7);
    emit(mq_receive(queue, bytes, 8, &priority) == 1 && bytes[0] == 'c' && priority == 7);
    emit(mq_receive(queue, bytes, 8, NULL) == 1 && bytes[0] == 'a');
    errno = 0; emit(mq_receive(queue, bytes, 8, NULL) == -1 && errno == EAGAIN);
    emit(!mq_send(queue, NULL, 0, 0) && mq_receive(queue, bytes, 8, &priority) == 0 && !priority);
    attr.mq_flags = 0;
    errno = 0; emit(mq_setattr(queue, &attr, (void *)(uintptr_t)(UINT32_MAX - 1)) == -1 && errno == EFAULT);
    emit(!mq_getattr(queue, &info) && info.mq_flags == O_NONBLOCK);
    emit(!mq_setattr(queue, &attr, NULL));
    attr.mq_flags = O_APPEND;
    errno = 0; emit(mq_setattr(queue, &attr, NULL) == -1 && errno == EINVAL);
    emit(!mq_getattr(queue, &info) && !info.mq_flags && info.mq_maxmsg == 3 && info.mq_msgsize == 8);
    attr.mq_flags = 0;
    struct timespec expired = {0}, invalid = {.tv_nsec = 1000000000};
    errno = 0; emit(mq_timedreceive(queue, bytes, 8, NULL, &expired) == -1 && errno == ETIMEDOUT);
    errno = 0; emit(mq_timedreceive(queue, bytes, 8, NULL, &invalid) == -1 && errno == EINVAL);
    mqd_t read_only = mq_open("/public", O_RDONLY | O_NONBLOCK);
    mqd_t write_only = mq_open("/public", O_WRONLY);
    errno = 0; emit(mq_send(read_only, "x", 1, 0) == -1 && errno == EBADF);
    errno = 0; emit(mq_receive(write_only, bytes, 8, NULL) == -1 && errno == EBADF);
    emit(!mq_close(read_only) && !mq_close(write_only));
    pid_t child = fork();
    if (!child) { attr.mq_flags = O_NONBLOCK; _Exit(mq_setattr(queue, &attr, NULL) || mq_send(queue, "fork", 4, 2)); }
    int status = -1;
    emit(child > 0 && waitpid(child, &status, 0) == child && !status);
    emit(!mq_getattr(queue, &info) && info.mq_flags == O_NONBLOCK);
    emit(mq_receive(queue, bytes, 8, &priority) == 4 && !memcmp(bytes, "fork", 4) && priority == 2);
    child = fork();
    if (!child) {
        char number[24]; snprintf(number, sizeof(number), "%d", queue);
        char *arguments[] = {"/tmp/posix-message.wasm", "exec", number, NULL};
        execv(arguments[0], arguments); _Exit(82);
    }
    status = -1;
    emit(child > 0 && waitpid(child, &status, 0) == child && !status);
    emit(mq_receive(queue, bytes, 8, &priority) == 4 && !memcmp(bytes, "exec", 4) && priority == 3);
    emit(!mq_unlink("/public"));
    errno = 0; emit(mq_open("/public", O_RDONLY) == -1 && errno == ENOENT);
    mqd_t replacement = mq_open("/public", O_CREAT | O_EXCL | O_RDWR | O_NONBLOCK, 0600, &attr);
    emit(replacement >= 0 && !mq_send(queue, "old", 3, 1));
    errno = 0; emit(mq_receive(replacement, bytes, 8, NULL) == -1 && errno == EAGAIN);
    emit(mq_receive(queue, bytes, 8, NULL) == 3 && !memcmp(bytes, "old", 3));
    emit(!mq_close(queue) && !mq_close(replacement) && !mq_unlink("/public"));
    errno = 0; emit(mq_getattr(queue, &info) == -1 && errno == EBADF);
    int descriptors[64];
    queue = mq_open("/limit", O_CREAT | O_RDWR, 0600, &attr);
    descriptors[0] = queue;
    unsigned opened = queue >= 0;
    while (opened < 64 && (descriptors[opened] = mq_open("/limit", O_RDWR)) >= 0) opened++;
    errno = 0; emit(opened == 64 && mq_open("/limit", O_RDWR) == -1 && errno == EMFILE);
    for (unsigned i = 0; i < opened; i++) if (mq_close(descriptors[i])) return 84;
    emit(!mq_unlink("/limit"));
#ifdef WASTE_SHARED_MEMORY_V1
    struct sigaction action = {0}; action.sa_handler = caught; action.sa_flags = SA_RESTART;
    emit(!sigaction(SIGUSR1, &action, NULL));
    for (unsigned mode = 0; mode < 14; mode++) waits(mode);
#endif
    return write(1, observations, used * 4) == (ssize_t)(used * 4) ? 0 : 83;
}
