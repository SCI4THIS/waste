#include <sys/mman.h>
#include <errno.h>
#include <unistd.h>
#include "include/cancellation.h"

extern int waste_env_msync(void *, size_t, int)
    __attribute__((import_module("env"), import_name("msync")));

int msync(void *address, size_t length, int flags) {
    WASTE_CANCEL_POINT_BEGIN();
    int result = waste_env_msync(address, length, flags);
    WASTE_CANCEL_POINT_END();
    return result;
}

extern int waste_kernel_shm_open_v1(const char *, int, mode_t)
    __attribute__((import_module("waste_kernel"), import_name("shm_open_v1")));

int shm_open(const char *name, int flags, mode_t mode) {
    int status=waste_kernel_shm_open_v1(name,flags,mode);
    if(status<0){errno=-status;return -1;}return status;
}

extern int waste_kernel_posix_madvise_v1(void *, size_t, int)
    __attribute__((import_module("waste_kernel"),
                   import_name("posix_madvise_v1")));

int posix_madvise(void *address, size_t length, int advice) {
    return waste_kernel_posix_madvise_v1(address, length, advice);
}

int madvise(void *address, size_t length, int advice) {
    int status = posix_madvise(address, length, advice);
    if (status) { errno = status; return -1; }
    return 0;
}

int mincore(void *address, size_t length, char *vector) {
    if (!vector || !length) { errno = EINVAL; return -1; }
    int status = posix_madvise(address, length, POSIX_MADV_NORMAL);
    if (status) { errno = status; return -1; }
    size_t page_size = (size_t)getpagesize();
    size_t pages = length / page_size + (length % page_size != 0);
    /* Guest memory has no paging or swap. A validated mapped page is
       resident in the runtime's linear-memory address space. */
    for (size_t i = 0; i < pages; ++i) vector[i] = 1;
    return 0;
}
