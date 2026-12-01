/* Named queues live in the engine, with shared open-description flags. */
#include <mqueue.h>
#include <stdarg.h>
#include <stdint.h>
#include <errno.h>
#include "include/cancellation.h"

extern int waste_kernel_mqueue_v1(unsigned, uintptr_t, void *, unsigned,
                                 unsigned, void *, const struct timespec *)
    __attribute__((import_module("waste_kernel"), import_name("mqueue_v1")));

static int queue_result(int status) {
    if (status < 0) { errno = -status; return -1; }
    return status;
}
mqd_t mq_open(const char *name, int flags, ...) {
    mode_t mode = 0;
    struct mq_attr *attributes = NULL;
    if (flags & O_CREAT) {
        va_list arguments;
        va_start(arguments, flags);
        mode = va_arg(arguments, mode_t);
        attributes = va_arg(arguments, struct mq_attr *);
        va_end(arguments);
    }
    return queue_result(waste_kernel_mqueue_v1(WASTE_MQ_OPEN, (uintptr_t)name,
        attributes, flags, mode, NULL, NULL));
}
int mq_close(mqd_t descriptor) {
    return queue_result(waste_kernel_mqueue_v1(WASTE_MQ_CLOSE, descriptor, NULL, 0, 0, NULL, NULL));
}
int mq_unlink(const char *name) {
    return queue_result(waste_kernel_mqueue_v1(WASTE_MQ_UNLINK, (uintptr_t)name, NULL, 0, 0, NULL, NULL));
}
int mq_getattr(mqd_t descriptor, struct mq_attr *attributes) {
    return queue_result(waste_kernel_mqueue_v1(WASTE_MQ_GETATTR, descriptor, attributes, 0, 0, NULL, NULL));
}
int mq_setattr(mqd_t descriptor, const struct mq_attr *attributes, struct mq_attr *old) {
    return queue_result(waste_kernel_mqueue_v1(WASTE_MQ_SETATTR, descriptor, (void *)attributes, 0, 0, old, NULL));
}
static int queue_send(mqd_t descriptor, const char *bytes, size_t length, unsigned priority,
                       const struct timespec *deadline, int timed) {
    WASTE_CANCEL_POINT_BEGIN();
    int status = timed && !deadline ? -EFAULT : waste_kernel_mqueue_v1(WASTE_MQ_SEND,
        descriptor, (void *)bytes, length, priority, NULL, deadline);
    WASTE_CANCEL_POINT_END();
    return queue_result(status);
}
int mq_timedsend(mqd_t descriptor, const char *bytes, size_t length, unsigned priority,
                 const struct timespec *deadline) {
    return queue_send(descriptor, bytes, length, priority, deadline, 1);
}
int mq_send(mqd_t descriptor, const char *bytes, size_t length, unsigned priority) {
    return queue_send(descriptor, bytes, length, priority, NULL, 0);
}
static ssize_t queue_receive(mqd_t descriptor, char *bytes, size_t capacity, unsigned *priority,
                              const struct timespec *deadline, int timed) {
    WASTE_CANCEL_POINT_BEGIN();
    int status = timed && !deadline ? -EFAULT : waste_kernel_mqueue_v1(WASTE_MQ_RECEIVE,
        descriptor, bytes, capacity, 0, priority, deadline);
    WASTE_CANCEL_POINT_END();
    return queue_result(status);
}
ssize_t mq_timedreceive(mqd_t descriptor, char *bytes, size_t capacity, unsigned *priority,
                        const struct timespec *deadline) {
    return queue_receive(descriptor, bytes, capacity, priority, deadline, 1);
}
ssize_t mq_receive(mqd_t descriptor, char *bytes, size_t capacity, unsigned *priority) {
    return queue_receive(descriptor, bytes, capacity, priority, NULL, 0);
}
