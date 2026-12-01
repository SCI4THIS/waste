/* Observe pending cancellation through real public libc entry points. */
#include <pthread.h>
#include <semaphore.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <termios.h>
#include <poll.h>
#include <sys/select.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/msg.h>
#include <sys/wait.h>
#include <mqueue.h>
#include <aio.h>
#include <errno.h>
#include <stdint.h>

enum {
#define CANCEL_API(name, family) API_##name,
#include "cancellation-api.def"
#undef CANCEL_API
    API_COUNT
};
typedef struct {
    unsigned api, returned, cleanup, key, sequence, stack_ok, disabled, lock_ok;
    int fd, sysv, condition_owner;
    int disabled_request, created_fd, rw_owned, rw_released;
    mqd_t queue;
    FILE *stream;
    pthread_t target;
    pthread_mutex_t mutex;
    pthread_cond_t condition;
    pthread_rwlock_t rwlock;
    FILE *opened;
    sem_t semaphore;
    void *mapping;
    char *line;
    size_t capacity;
    volatile unsigned ready;
    int blocked;
} context;
static pthread_key_t key;
/* Private allocator observations, used only at quiescent thread boundaries. */
extern int32_t waste_heap_base(void);
extern int32_t waste_heap_end(void);
static uint64_t allocated_bytes(void) {
    uint32_t address = (uint32_t)waste_heap_base(), end = (uint32_t)waste_heap_end();
    uint64_t total = 0;
    while (address < end) {
        uint32_t tag, footer;
        memcpy(&tag, (const void *)(uintptr_t)address, sizeof(tag));
        uint32_t size = tag & ~1u;
        if (size < 32 || (size & 15u) || size > end - address) _Exit(86);
        memcpy(&footer, (const void *)(uintptr_t)(address + size - 4), sizeof(footer));
        if (footer != tag) _Exit(87);
        if (tag & 1u) total += size;
        address += size;
    }
    return total;
}
static uint32_t output[1024], used;
static void emit(int value) { output[used++] = value; }
typedef struct { context *data; volatile uint32_t canary[16]; } cleanup_argument;
static void cleanup(void *pointer) {
    cleanup_argument *argument = pointer;
    context *data = argument->data;
    data->cleanup++; data->sequence = data->sequence * 10 + 1;
    data->stack_ok = 1;
    for (unsigned i = 0; i < 16; i++) data->stack_ok &= argument->canary[i] == UINT32_C(0x6d000000) + i;
    int old = -1;
    data->disabled = !pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, &old) && old == PTHREAD_CANCEL_DISABLE;
    if (data->created_fd >= 0) { close(data->created_fd); data->created_fd = -1; }
    if (data->opened) { fclose(data->opened); data->opened = NULL; }
    if (data->rw_owned) { pthread_rwlock_unlock(&data->rwlock); data->rw_owned = 0; }
    if (data->condition_owner) data->lock_ok = !pthread_mutex_unlock(&data->mutex);
    else if (data->stream) {
        data->lock_ok = !ftrylockfile(data->stream);
        if (data->lock_ok) funlockfile(data->stream);
    } else data->lock_ok = 1;
}
static void key_destructor(void *pointer) {
    context *data = pointer;
    data->key++; data->sequence = data->sequence * 10 + 2;
}
static int formatted(FILE *stream, const char *format, ...) {
    va_list arguments; va_start(arguments, format);
    int result = vfprintf(stream, format, arguments);
    va_end(arguments); return result;
}
static int formatted_stdout(const char *format, ...) {
    va_list arguments; va_start(arguments, format);
    int result = vprintf(format, arguments);
    va_end(arguments); return result;
}
static void operation(context *data) {
    char byte = 'x'; char buffer[8];
    struct timespec zero = {0}; struct timeval timeout = {0};
    sigset_t set; sigemptyset(&set); sigaddset(&set, SIGUSR2);
    siginfo_t info; int number;
    struct iovec vector = {&byte, 0};
    struct flock lock = {.l_type = F_WRLCK, .l_whence = SEEK_SET};
    struct { long type; char value; } message = {1, 'm'};
    switch (data->api) {
      case API_read: (void)read(data->fd, &byte, 0); break;
      case API_write: (void)write(data->fd, &byte, 0); break;
      case API_readv: (void)readv(data->fd, &vector, 1); break;
      case API_writev: (void)writev(data->fd, &vector, 1); break;
      case API_pread: (void)pread(data->fd, &byte, 0, 0); break;
      case API_pwrite: (void)pwrite(data->fd, &byte, 0, 0); break;
      case API_open: data->created_fd = open("/tmp/cancel-must-not-create", O_CREAT | O_RDWR, 0600); break;
      case API_openat: data->created_fd = openat(AT_FDCWD, "/tmp/cancel-must-not-create", O_CREAT | O_RDWR, 0600); break;
      case API_creat: data->created_fd = creat("/tmp/cancel-must-not-create", 0600); break;
      case API_close: (void)close(data->fd); break;
      case API_fsync: (void)fsync(data->fd); break;
      case API_fdatasync: (void)fdatasync(data->fd); break;
      case API_msync: (void)msync(data->mapping, 65536, MS_SYNC); break;
      case API_fcntl: (void)fcntl(data->fd, F_SETLKW, &lock); break;
      case API_lockf: (void)lockf(data->fd, F_LOCK, 0); break;
      case API_select: (void)select(0, NULL, NULL, NULL, &timeout); break;
      case API_pselect: (void)pselect(0, NULL, NULL, NULL, &zero, NULL); break;
      case API_poll: (void)poll(NULL, 0, 0); break;
      case API_nanosleep: (void)nanosleep(&zero, NULL); break;
      case API_sleep: (void)sleep(0); break;
      case API_usleep: (void)usleep(0); break;
      case API_clock_nanosleep: (void)clock_nanosleep(CLOCK_MONOTONIC, 0, &zero, NULL); break;
      case API_tcdrain: (void)tcdrain(1); break;
      case API_wait: (void)wait(NULL); break;
      case API_waitpid: (void)waitpid(-1, NULL, 0); break;
      case API_waitid: (void)waitid(P_PID, (id_t)getpid(), &info, WEXITED); break;
      case API_sigwait: (void)sigwait(&set, &number); break;
      case API_sigwaitinfo: (void)sigwaitinfo(&set, &info); break;
      case API_sigtimedwait: (void)sigtimedwait(&set, &info, &zero); break;
      case API_pthread_join: (void)pthread_join(data->target, NULL); break;
      case API_pthread_testcancel: pthread_testcancel(); break;
      case API_sem_wait: (void)sem_wait(&data->semaphore); break;
      case API_sem_timedwait: (void)sem_timedwait(&data->semaphore, &zero); break;
      case API_pthread_cond_timedwait: (void)pthread_cond_timedwait(&data->condition, &data->mutex, &zero); break;
      case API_pthread_cond_clockwait: (void)pthread_cond_clockwait(&data->condition, &data->mutex, CLOCK_MONOTONIC, &zero); break;
      case API_pthread_rwlock_rdlock: data->rw_owned = !pthread_rwlock_rdlock(&data->rwlock); break;
      case API_pthread_rwlock_wrlock: data->rw_owned = !pthread_rwlock_wrlock(&data->rwlock); break;
      case API_pthread_rwlock_timedrdlock: data->rw_owned = !pthread_rwlock_timedrdlock(&data->rwlock, &zero); break;
      case API_pthread_rwlock_timedwrlock: data->rw_owned = !pthread_rwlock_timedwrlock(&data->rwlock, &zero); break;
      case API_mq_send: (void)mq_send(data->queue, "m", 1, 0); break;
      case API_mq_receive: (void)mq_receive(data->queue, &byte, 1, NULL); break;
      case API_mq_timedsend: (void)mq_timedsend(data->queue, "m", 1, 0, &zero); break;
      case API_mq_timedreceive: (void)mq_timedreceive(data->queue, &byte, 1, NULL, &zero); break;
      case API_msgsnd: (void)msgsnd(data->sysv, &message, 1, 0); break;
      case API_msgrcv: (void)msgrcv(data->sysv, &message, 1, 0, 0); break;
      case API_aio_suspend: (void)aio_suspend(NULL, 0, NULL); break;
      case API_lio_listio: (void)lio_listio(LIO_WAIT, NULL, 0, NULL); break;
      case API_accept: (void)accept(-1, NULL, NULL); break;
      case API_connect: (void)connect(-1, NULL, 0); break;
      case API_send: (void)send(-1, NULL, 0, 0); break;
      case API_sendto: (void)sendto(-1, NULL, 0, 0, NULL, 0); break;
      case API_sendmsg: (void)sendmsg(-1, NULL, 0); break;
      case API_recv: (void)recv(-1, NULL, 0, 0); break;
      case API_recvfrom: (void)recvfrom(-1, NULL, 0, 0, NULL, NULL); break;
      case API_recvmsg: (void)recvmsg(-1, NULL, 0); break;
      case API_fopen: data->opened = fopen("/tmp/cancel-must-not-create", "w"); break;
      case API_fclose: (void)fclose(data->stream); if (data->disabled_request) data->stream = NULL; break;
      case API_fflush: (void)fflush(data->stream); break;
      case API_fseek: (void)fseek(data->stream, 0, SEEK_SET); break;
      case API_fseeko: (void)fseeko(data->stream, 0, SEEK_SET); break;
      case API_ftell: (void)ftell(data->stream); break;
      case API_ftello: (void)ftello(data->stream); break;
      case API_rewind: rewind(data->stream); break;
      case API_fgetc: (void)fgetc(data->stream); break;
      case API_getc: (void)getc(data->stream); break;
      case API_fread: (void)fread(buffer, 1, 1, data->stream); break;
      case API_fgets: (void)fgets(buffer, 1, data->stream); break;
      case API_getdelim: (void)getdelim(&data->line, &data->capacity, '\n', data->stream); break;
      case API_getline: (void)getline(&data->line, &data->capacity, data->stream); break;
      case API_fwrite: (void)fwrite("", 1, 0, data->stream); break;
      case API_fputc: (void)fputc('x', data->stream); break;
      case API_putc: (void)putc('x', data->stream); break;
      case API_putchar: (void)putchar('x'); break;
      case API_fputs: (void)fputs("", data->stream); break;
      case API_puts: (void)puts(""); break;
      case API_fprintf: (void)fprintf(data->stream, "%s", data->blocked ? "blocked formatter" : ""); break;
      case API_printf: (void)printf("%s", data->blocked ? "blocked formatter" : ""); break;
      case API_vfprintf: (void)formatted(data->stream, "%s", data->blocked ? "blocked formatter" : ""); break;
      case API_vprintf: (void)formatted_stdout("%s", data->blocked ? "blocked formatter" : ""); break;
      case API_perror: perror("blocked formatter"); break;
      default: _Exit(70);
    }
}
static void *target(void *unused) { (void)unused; return (void *)77; }
static void *worker(void *pointer) {
    context *data = pointer;
    cleanup_argument argument = {.data = data};
    for (unsigned i = 0; i < 16; i++) argument.canary[i] = UINT32_C(0x6d000000) + i;
    if (pthread_setspecific(key, data)) _Exit(71);
    pthread_cleanup_push(cleanup, &argument);
    if (data->condition_owner && pthread_mutex_lock(&data->mutex)) _Exit(72);
    if (data->api == API_sigwait || data->api == API_sigwaitinfo || data->api == API_sigtimedwait)
        if (pthread_kill(pthread_self(), SIGUSR2)) _Exit(73);
    if (data->disabled_request && pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, NULL)) _Exit(88);
    if (!data->blocked && pthread_cancel(pthread_self())) _Exit(74);
    __atomic_store_n(&data->ready, 1, __ATOMIC_RELEASE);
    operation(data);
    data->returned++;
    if (data->disabled_request && pthread_setcancelstate(PTHREAD_CANCEL_ENABLE, NULL)) _Exit(89);
    pthread_testcancel(); /* Keep a missing entry point observable without hanging cleanup. */
    pthread_cleanup_pop(0);
    return (void *)55;
}
static void run(unsigned api, int blocked, int disabled) {
    context data = {.api = api, .fd = -1, .sysv = -1, .queue = -1, .blocked = blocked,
        .disabled_request = disabled, .created_fd = -1};
    FILE *saved_out = stdout, *saved_error = stderr;
    int pipes[2] = {-1, -1};
    data.fd = open("/tmp/cancel-matrix-data", O_CREAT | O_TRUNC | O_RDWR, 0600);
    if (data.fd < 0 || write(data.fd, "abc", 3) != 3 || lseek(data.fd, 0, SEEK_SET)) _Exit(75);
    if (sem_init(&data.semaphore, 0, 1) || pthread_mutex_init(&data.mutex, NULL) || pthread_cond_init(&data.condition, NULL)) _Exit(76);
    data.condition_owner = api == API_pthread_cond_timedwait || api == API_pthread_cond_clockwait;
    int rw = api >= API_pthread_rwlock_rdlock && api <= API_pthread_rwlock_timedwrlock;
    if (rw && (pthread_rwlock_init(&data.rwlock, NULL) || pthread_rwlock_wrlock(&data.rwlock))) _Exit(90);
    if (api == API_pthread_join && pthread_create(&data.target, NULL, target, NULL)) _Exit(77);
    if (api >= API_fopen) {
        if (blocked) {
            char fill[4096]; memset(fill, 'q', sizeof(fill));
            if (pipe(pipes) || write(pipes[1], fill, sizeof(fill)) != sizeof(fill)) _Exit(78);
            data.stream = fdopen(pipes[1], "w");
        } else {
            data.stream = fopen("/tmp/cancel-stream", "w+");
            if (!data.stream || fwrite("abc", 1, 3, data.stream) != 3 || fseek(data.stream, 0, SEEK_SET)) _Exit(79);
            if (api >= API_fgetc && api <= API_getline) while (fgetc(data.stream) != EOF) {}
        }
        if (!data.stream) _Exit(80);
        stdout = stderr = data.stream;
    }
    if (api == API_msync) {
        data.mapping = mmap(NULL, 65536, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (data.mapping == MAP_FAILED) _Exit(81);
    }
    if (api >= API_mq_send && api <= API_mq_timedreceive) {
        struct mq_attr attributes = {.mq_maxmsg = 2, .mq_msgsize = 1};
        data.queue = mq_open("/cancel-matrix", O_CREAT | O_EXCL | O_RDWR, 0600, &attributes);
        if (data.queue < 0 || mq_send(data.queue, "m", 1, 0)) _Exit(82);
    }
    if (api == API_msgsnd || api == API_msgrcv) {
        data.sysv = msgget(IPC_PRIVATE, 0600);
        struct { long type; char value; } message = {1, 'm'};
        if (data.sysv < 0 || msgsnd(data.sysv, &message, 1, 0)) _Exit(83);
    }
    pthread_t thread;
    uint64_t heap_before = blocked ? allocated_bytes() : 0;
    emit(!pthread_create(&thread, NULL, worker, &data));
    if (disabled && rw) {
        while (!__atomic_load_n(&data.ready, __ATOMIC_ACQUIRE)) sched_yield();
        if (pthread_rwlock_unlock(&data.rwlock)) _Exit(91);
        data.rw_released = 1;
    }
    if (blocked) {
        while (!__atomic_load_n(&data.ready, __ATOMIC_ACQUIRE)) sched_yield();
        usleep(2000);
        emit(!pthread_cancel(thread));
    }
    void *result = NULL;
    emit(!pthread_join(thread, &result) && result == PTHREAD_CANCELED);
    if (data.stream) {
        int acquired = !ftrylockfile(data.stream);
        data.lock_ok &= acquired;
        if (acquired) funlockfile(data.stream);
    }
    emit(data.returned == (unsigned)disabled);
    emit(data.cleanup == 1 && data.key == 1 && data.sequence == 12);
    emit(data.stack_ok && data.disabled && data.lock_ok);
    int resources = (fcntl(data.fd, F_GETFD) >= 0) == !(disabled && api == API_close);
    if (api == API_pthread_join) { void *value = NULL; int status = pthread_join(data.target, &value); resources &= disabled ? status != 0 : !status && value == (void *)77; }
    if (api == API_sem_wait || api == API_sem_timedwait) { int value = -1; resources &= !sem_getvalue(&data.semaphore, &value) && value == !disabled; }
    if (rw) {
        if (!data.rw_released) resources &= !pthread_rwlock_unlock(&data.rwlock);
        resources &= !pthread_rwlock_destroy(&data.rwlock);
    }
    if (data.queue >= 0) { struct mq_attr attributes; long expected = disabled ? (api == API_mq_send || api == API_mq_timedsend ? 2 : 0) : 1; resources &= !mq_getattr(data.queue, &attributes) && attributes.mq_curmsgs == expected; mq_close(data.queue); mq_unlink("/cancel-matrix"); }
    if (data.sysv >= 0) { struct msqid_ds attributes; unsigned expected = disabled ? (api == API_msgsnd ? 2 : 0) : 1; resources &= !msgctl(data.sysv, IPC_STAT, &attributes) && attributes.msg_qnum == expected; msgctl(data.sysv, IPC_RMID, NULL); }
    if (api == API_open || api == API_openat || api == API_creat || api == API_fopen) {
        resources &= (access("/tmp/cancel-must-not-create", F_OK) == 0) == disabled;
        if (disabled) unlink("/tmp/cancel-must-not-create");
    }
    emit(resources);
    if (blocked) emit(allocated_bytes() == heap_before);
    stdout = saved_out; stderr = saved_error;
    if (data.stream && data.lock_ok) fclose(data.stream);
    if (pipes[0] >= 0) close(pipes[0]);
    if (data.mapping) munmap(data.mapping, 65536);
    free(data.line); close(data.fd);
    sem_destroy(&data.semaphore); pthread_cond_destroy(&data.condition); pthread_mutex_destroy(&data.mutex);
}
int main(void) {
    sigset_t blocked; sigemptyset(&blocked); sigaddset(&blocked, SIGUSR2);
    if (pthread_sigmask(SIG_BLOCK, &blocked, NULL) || pthread_key_create(&key, key_destructor)) return 84;
    /* Completion notifications are a separate, explicitly unavailable
     * capability; rejecting them must not enqueue I/O or alter the file. */
    int fd = open("/tmp/cancel-notification", O_CREAT | O_TRUNC | O_RDWR, 0600);
    if (fd < 0 || write(fd, "abc", 3) != 3) return 92;
    for (unsigned i = 0; i < 2; i++) {
        struct aiocb request = {0};
        request.aio_fildes = fd; request.aio_buf = (void *)"z"; request.aio_nbytes = 1;
        request.aio_sigevent.sigev_notify = i ? SIGEV_THREAD : SIGEV_SIGNAL;
        errno = 0; emit(aio_read(&request) == -1 && errno == ENOTSUP);
        errno = 0; emit(aio_error(&request) == -1 && errno == EINVAL);
        request.aio_lio_opcode = LIO_WRITE;
        struct aiocb *list[] = {&request};
        struct sigevent event = {.sigev_notify = i ? SIGEV_THREAD : SIGEV_SIGNAL};
        errno = 0; emit(lio_listio(LIO_NOWAIT, list, 1, &event) == -1 && errno == ENOTSUP);
        char byte = 0;
        errno = 0; int missing = aio_error(&request) == -1 && errno == EINVAL;
        emit(missing && pread(fd, &byte, 1, 0) == 1 && byte == 'a');
    }
    close(fd);
    for (unsigned disabled = 0; disabled < 2; disabled++)
        for (unsigned i = 0; i < API_COUNT; i++) run(i, 0, disabled);
    for (unsigned i = API_fprintf; i <= API_perror; i++) run(i, 1, 0);
    pthread_key_delete(key);
    _Exit(write(1, output, used * 4) == (ssize_t)(used * 4) ? 0 : 85);
}
