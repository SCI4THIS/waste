/* Asynchronous requests and suspend interests are owned by the engine. */
#include <aio.h>
#include <stdint.h>
#include <errno.h>
#include "include/cancellation.h"

extern int waste_kernel_aio_v1(unsigned, uintptr_t, uintptr_t, uintptr_t, uintptr_t)
    __attribute__((import_module("waste_kernel"), import_name("aio_v1")));

static int aio_result(int status) {
    if (status < 0) { errno = -status; return -1; }
    return status;
}
int aio_read(struct aiocb *control) {
    return aio_result(waste_kernel_aio_v1(WASTE_AIO_READ, (uintptr_t)control, 0, 0, 0));
}
int aio_write(struct aiocb *control) {
    return aio_result(waste_kernel_aio_v1(WASTE_AIO_WRITE, (uintptr_t)control, 0, 0, 0));
}
int aio_read64(struct aiocb *control) {
    return aio_result(waste_kernel_aio_v1(WASTE_AIO_READ | WASTE_AIO_OFFSET64, (uintptr_t)control, 0, 0, 0));
}
int aio_write64(struct aiocb *control) {
    return aio_result(waste_kernel_aio_v1(WASTE_AIO_WRITE | WASTE_AIO_OFFSET64, (uintptr_t)control, 0, 0, 0));
}
int aio_fsync(int operation, struct aiocb *control) {
    return aio_result(waste_kernel_aio_v1(WASTE_AIO_FSYNC, (uintptr_t)control, operation, 0, 0));
}
int aio_error(const struct aiocb *control) {
    return aio_result(waste_kernel_aio_v1(WASTE_AIO_ERROR, (uintptr_t)control, 0, 0, 0));
}
ssize_t aio_return(struct aiocb *control) {
    return aio_result(waste_kernel_aio_v1(WASTE_AIO_RETURN, (uintptr_t)control, 0, 0, 0));
}
int aio_cancel(int descriptor, struct aiocb *control) {
    return aio_result(waste_kernel_aio_v1(WASTE_AIO_CANCEL, descriptor, (uintptr_t)control, 0, 0));
}
int aio_suspend(const struct aiocb *const list[], int count, const struct timespec *timeout) {
    WASTE_CANCEL_POINT_BEGIN();
    int status = waste_kernel_aio_v1(WASTE_AIO_SUSPEND, (uintptr_t)list, count, (uintptr_t)timeout, 0);
    WASTE_CANCEL_POINT_END();
    return aio_result(status);
}
static int list_io(unsigned operation, int mode, struct aiocb *const list[], int count, struct sigevent *event) {
    if (mode == LIO_WAIT) WASTE_CANCEL_POINT_BEGIN();
    int status = waste_kernel_aio_v1(operation, (uintptr_t)list, count, mode, (uintptr_t)event);
    if (mode == LIO_WAIT) WASTE_CANCEL_POINT_END();
    return aio_result(status);
}
int lio_listio(int mode, struct aiocb *const list[], int count, struct sigevent *event) {
    return list_io(WASTE_AIO_LISTIO, mode, list, count, event);
}
int lio_listio64(int mode, struct aiocb *const list[], int count, struct sigevent *event) {
    return list_io(WASTE_AIO_LISTIO | WASTE_AIO_OFFSET64, mode, list, count, event);
}
