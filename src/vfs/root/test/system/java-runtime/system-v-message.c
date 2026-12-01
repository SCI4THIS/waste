/* Observations for engine-owned queues; expectations live in the WAST. */
#include <sys/msg.h>
#include <sys/wait.h>
#include <pthread.h>
#include <semaphore.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <stdint.h>
#include <unistd.h>
#include <errno.h>

static uint32_t output[256], used;
static void emit(int value) { output[used++] = (uint32_t)value; }
struct message { long type; char data[16]; };
static struct message sent = {4, "a"};
#ifdef WASTE_SHARED_MEMORY_V1
static int queue_id;
static unsigned mode, cleaned, returned, caught_count;
static int call_result, call_error;
static struct message observed;
static sem_t ready;
static void cleanup(void *unused) { (void)unused; cleaned++; }
static void caught(int number) { (void)number; caught_count++; }
static void *operation(void *unused) {
    (void)unused;
    pthread_cleanup_push(cleanup, NULL);
    if (mode >= 8 && mode <= 9) pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, NULL);
    if (mode == 6 || mode == 7) pthread_cancel(pthread_self());
    if (sem_post(&ready)) _Exit(80);
    errno = 77;
    struct message outgoing = {4, "b"};
    call_result = mode & 1 ? msgsnd(queue_id, &outgoing, 1, 0) :
        (int)msgrcv(queue_id, &observed, sizeof(observed.data), 0, 0);
    call_error = errno;
    returned++;
    if (mode >= 8 && mode <= 9) {
        pthread_setcancelstate(PTHREAD_CANCEL_ENABLE, NULL);
        pthread_testcancel();
    }
    pthread_cleanup_pop(0);
    return (void *)55;
}
static void waits(unsigned selected) {
    mode = selected; cleaned = returned = caught_count = 0;
    call_result = call_error = 0; memset(&observed, 0, sizeof(observed));
    queue_id = msgget(IPC_PRIVATE, 0600);
    struct msqid_ds info;
    if (queue_id < 0 || msgctl(queue_id, IPC_STAT, &info)) _Exit(81);
    info.msg_qbytes = 1;
    if (msgctl(queue_id, IPC_SET, &info) || sem_init(&ready, 0, 0)) _Exit(82);
    if ((mode & 1) && mode != 7 && msgsnd(queue_id, &sent, 1, 0)) _Exit(83);
    pthread_t thread;
    emit(pthread_create(&thread, NULL, operation, NULL) == 0);
    if (sem_wait(&ready)) _Exit(84);
    /* The private kernel/ABI gate proves enrolled-wait transitions exactly.
     * This public fixture also exercises real pthread wrappers and cleanup. */
    if (mode != 6 && mode != 7) usleep(2000);
    if (mode >= 12) {
        pid_t child = fork();
        if (!child) _Exit(msgctl(queue_id, IPC_RMID, NULL) ? 97 : 0);
        int status = -1;
        emit(child > 0 && waitpid(child, &status, 0) == child && status == 0);
    } else if (mode < 2 || mode >= 8) emit(pthread_cancel(thread) == 0);
    else if (mode < 4) emit(msgctl(queue_id, IPC_RMID, NULL) == 0);
    else if (mode < 6) emit(pthread_kill(thread, SIGUSR1) == 0);
    else emit(1);
    if (mode == 8 || mode == 10) {
        struct message wake = {4, "b"};
        if (msgsnd(queue_id, &wake, 1, 0)) _Exit(85);
    } else if (mode == 9 || mode == 11) {
        struct message removed;
        if (msgrcv(queue_id, &removed, sizeof(removed.data), 0, 0) != 1) _Exit(86);
    }
    void *result = NULL;
    emit(pthread_join(thread, &result) == 0);
    int canceled = mode < 2 || (mode >= 6 && mode <= 11);
    emit(result == (canceled ? PTHREAD_CANCELED : (void *)55));
    emit(cleaned == (unsigned)canceled);
    emit(returned == (unsigned)(!canceled || mode == 8 || mode == 9));
    if ((mode >= 2 && mode <= 5) || mode >= 12)
        emit(call_result == -1 && call_error == (mode < 4 || mode >= 12 ? EIDRM : EINTR));
    else if (mode == 8) emit(call_result == 1 && observed.type == 4 && observed.data[0] == 'b');
    else if (mode == 9) emit(call_result == 0);
    else emit(1);
    emit(caught_count == (unsigned)(mode == 4 || mode == 5));
    if (mode < 2 || (mode >= 4 && mode < 12)) {
        unsigned count = (mode == 1 || mode == 5 || mode == 9 || mode == 10);
        emit(!msgctl(queue_id, IPC_STAT, &info) && info.msg_qnum == count);
        if (count) {
            struct message tail;
            emit(msgrcv(queue_id, &tail, sizeof(tail.data), 0, IPC_NOWAIT) == 1 &&
                tail.type == 4 && tail.data[0] == (mode == 9 || mode == 10 ? 'b' : 'a'));
        } else emit(1);
        emit(msgctl(queue_id, IPC_RMID, NULL) == 0);
    } else {
        errno = 0; emit(msgctl(queue_id, IPC_STAT, &info) == -1 && errno == EINVAL);
        int fresh = msgget(IPC_PRIVATE, 0600);
        emit(fresh > queue_id);
        emit(msgctl(fresh, IPC_RMID, NULL) == 0);
    }
    emit(sem_destroy(&ready) == 0);
}
#endif
int main(int argc, char **argv) {
    if (argc == 3 && !strcmp(argv[1], "exec")) {
        struct message value;
        int id = atoi(argv[2]);
        if (msgrcv(id, &value, sizeof(value.data), 0, IPC_NOWAIT) != 1 || value.data[0] != 'a') return 87;
        value.data[0] = 'b';
        return msgsnd(id, &value, 1, IPC_NOWAIT) ? 88 : 0;
    }
    struct message value = {5, "abcdef"}, received;
    struct msqid_ds info;
    int id = msgget(IPC_PRIVATE, 0600);
    emit(id > 0);
    emit(!msgctl(id, IPC_STAT, &info) && info.msg_qnum == 0 && info.msg_qbytes == 16384 &&
        info.msg_perm.uid == geteuid() && info.msg_perm.gid == getegid());
    int other = msgget(IPC_PRIVATE, 0600);
    emit(other > id && !msgctl(other, IPC_RMID, NULL));
    int named = msgget(0x123456, IPC_CREAT | IPC_EXCL | 0600);
    emit(named > 0 && msgget(0x123456, 0) == named);
    errno = 0; emit(msgget(0x123456, IPC_CREAT | IPC_EXCL) == -1 && errno == EEXIST);
    emit(!msgctl(named, IPC_RMID, NULL));
    other = msgget(0x123456, IPC_CREAT | 0600);
    emit(other > named && !msgctl(other, IPC_RMID, NULL));
    errno = 0; emit(msgctl(named, IPC_STAT, &info) == -1 && errno == EINVAL);
    value.type = 0; errno = 0; emit(msgsnd(id, &value, 1, 0) == -1 && errno == EINVAL);
    value.type = 5; errno = 0; emit(msgsnd(id, &value, 8193, IPC_NOWAIT) == -1 && errno == EINVAL);
    errno = 0; emit(msgsnd(id, &value, 1, 0x40000000) == -1 && errno == EINVAL);
    emit(!msgsnd(id, &value, 6, 0));
    value = (struct message){2, "two"}; emit(!msgsnd(id, &value, 3, 0));
    value = (struct message){2, "next"}; emit(!msgsnd(id, &value, 4, 0));
    value.type = 7; emit(!msgsnd(id, &value, 0, 0));
    emit(msgrcv(id, &received, 16, -7, 0) == 3 && received.type == 2 && !memcmp(received.data, "two", 3));
    emit(msgrcv(id, &received, 16, 2, 0) == 4 && !memcmp(received.data, "next", 4));
    emit(msgrcv(id, &received, 2, 5, MSG_NOERROR) == 2 && received.type == 5 && !memcmp(received.data, "ab", 2));
    emit(msgrcv(id, &received, 0, 7, 0) == 0 && received.type == 7);
    errno = 0; emit(msgrcv(id, &received, 16, 0, IPC_NOWAIT) == -1 && errno == ENOMSG);
    value = (struct message){9, "abcdef"}; emit(!msgsnd(id, &value, 6, 0));
    errno = 0; emit(msgrcv(id, &received, 2, 0, IPC_NOWAIT) == -1 && errno == E2BIG);
    errno = 0; emit(msgrcv(id, (void *)(uintptr_t)(UINT32_MAX - 1), 16, 0, IPC_NOWAIT) == -1 && errno == EFAULT);
    emit(!msgctl(id, IPC_STAT, &info) && info.msg_qnum == 1 && info.__msg_cbytes == 6);
    emit(msgrcv(id, &received, 16, 0, 0) == 6 && received.type == 9 && !memcmp(received.data, "abcdef", 6));
    errno = 0; emit(msgsnd(id, (void *)(uintptr_t)(UINT32_MAX - 1), 1, 0) == -1 && errno == EFAULT);
    errno = 0; emit(msgctl(id, IPC_STAT, (void *)(uintptr_t)(UINT32_MAX - 1)) == -1 && errno == EFAULT);
    errno = 0; emit(msgctl(id, IPC_SET, (void *)(uintptr_t)(UINT32_MAX - 1)) == -1 && errno == EFAULT);
    emit(!msgctl(id, IPC_STAT, &info) && info.msg_qnum == 0);
    info.msg_qbytes = 4; emit(!msgctl(id, IPC_SET, &info));
    errno = 0; emit(msgsnd(id, &value, 5, IPC_NOWAIT) == -1 && errno == EAGAIN);
    for (unsigned i = 0; i < 4; i++) if (msgsnd(id, &value, 0, 0)) return 89;
    errno = 0; emit(msgsnd(id, &value, 0, IPC_NOWAIT) == -1 && errno == EAGAIN);
    for (unsigned i = 0; i < 4; i++) if (msgrcv(id, &received, 0, 0, 0)) return 90;
#ifdef WASTE_SHARED_MEMORY_V1
    struct sigaction action = {0}; action.sa_handler = caught; action.sa_flags = SA_RESTART;
    emit(!sigaction(SIGUSR1, &action, NULL));
    for (unsigned i = 0; i < 14; i++) waits(i);
#endif

    /* Fork shares both existing queues and names created after the snapshot. */
    emit(!msgsnd(id, &sent, 1, 0));
    pid_t child = fork();
    if (!child) {
        struct message item;
        if (msgrcv(id, &item, 16, 0, IPC_NOWAIT) != 1 || item.data[0] != 'a') _Exit(91);
        item.data[0] = 'b';
        if (msgsnd(id, &item, 1, IPC_NOWAIT) || msgget(0x234567, IPC_CREAT | IPC_EXCL | 0600) < 0) _Exit(92);
        _Exit(0);
    }
    int status = -1;
    emit(child > 0 && waitpid(child, &status, 0) == child && status == 0);
    emit(msgrcv(id, &received, 16, 0, IPC_NOWAIT) == 1 && received.data[0] == 'b');
    other = msgget(0x234567, 0);
    emit(other > 0 && !msgctl(other, IPC_RMID, NULL));
    emit(!msgsnd(id, &sent, 1, 0));
    child = fork();
    if (!child) {
        char number[24]; snprintf(number, sizeof(number), "%d", id);
        char *arguments[] = {"/tmp/system-v-message.wasm", "exec", number, NULL};
        execv(arguments[0], arguments); _Exit(93);
    }
    status = -1; emit(child > 0 && waitpid(child, &status, 0) == child && status == 0);
    emit(msgrcv(id, &received, 16, 0, IPC_NOWAIT) == 1 && received.data[0] == 'b');
    key_t token = ftok("/dev/null", 0x42);
    emit(token == ftok("/dev/null", 0x42) && token != ftok("/dev/null", 0x43));
    errno = 0; emit(ftok("/tmp/message-missing", 1) == (key_t)-1 && errno == ENOENT);
    int ids[64]; unsigned created = 0;
    while (created < 64 && (ids[created] = msgget(IPC_PRIVATE, 0600)) >= 0) created++;
    emit(created == 63 && errno == ENOSPC);
    for (unsigned i = 0; i < created; i++) if (msgctl(ids[i], IPC_RMID, NULL)) return 94;
    emit(!msgctl(id, IPC_STAT, &info));
    info.msg_qbytes = 65536; emit(!msgctl(id, IPC_SET, &info));
    for (unsigned i = 0; i < 256; i++) if (msgsnd(id, &value, 0, 0)) return 95;
    errno = 0; emit(msgsnd(id, &value, 0, IPC_NOWAIT) == -1 && errno == EAGAIN);
    emit(!msgctl(id, IPC_STAT, &info) && info.msg_qnum == 256 && !info.__msg_cbytes);
    emit(!msgctl(id, IPC_RMID, NULL));
    return write(1, output, used * 4) == (ssize_t)(used * 4) ? 0 : 96;
}
