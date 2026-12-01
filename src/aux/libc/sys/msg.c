/* System V IPC uses engine-owned queues and resumable copied wait interests. */
#include <sys/msg.h>
#include <sys/stat.h>
#include <stdint.h>
#include <errno.h>
#include "../include/cancellation.h"

extern int waste_kernel_message_v1(unsigned, int, void *, unsigned, int64_t, int)
    __attribute__((import_module("waste_kernel"), import_name("message_v1")));

static int message_result(int status) {
    if (status < 0) { errno = -status; return -1; }
    return status;
}
int msgget(key_t key, int flags) {
    return message_result(waste_kernel_message_v1(WASTE_MESSAGE_GET, key, NULL, 0, 0, flags));
}
int msgctl(int id, int command, struct msqid_ds *info) {
    return message_result(waste_kernel_message_v1(WASTE_MESSAGE_CONTROL, id, info,
        command == IPC_SET || command == IPC_STAT ? sizeof(*info) : 0, 0, command));
}
int msgsnd(int id, const void *message, size_t length, int flags) {
    WASTE_CANCEL_POINT_BEGIN();
    int status = waste_kernel_message_v1(WASTE_MESSAGE_SEND, id, (void *)message, length, 0, flags);
    WASTE_CANCEL_POINT_END();
    return message_result(status);
}
ssize_t msgrcv(int id, void *message, size_t capacity, long selector, int flags) {
    WASTE_CANCEL_POINT_BEGIN();
    int status = waste_kernel_message_v1(WASTE_MESSAGE_RECEIVE, id, message, capacity, selector, flags);
    WASTE_CANCEL_POINT_END();
    return message_result(status);
}
key_t ftok(const char *path, int project) {
    struct stat info;
    if (stat(path, &info)) return (key_t)-1;
    return (key_t)(((uint32_t)project & 255u) << 24 |
        ((uint32_t)info.st_dev & 255u) << 16 | ((uint32_t)info.st_ino & 65535u));
}
