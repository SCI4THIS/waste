#ifdef WASTE_SHARED_MEMORY_V1
#include <waste/thread.h>
#include <errno.h>
#include <stddef.h>

extern int waste_kernel_thread_info_v1(uint64_t, struct waste_thread_info *, uint32_t)
    __attribute__((import_module("waste_kernel"), import_name("thread_info_v1")));

_Static_assert(sizeof(struct waste_thread_info) == WASTE_THREAD_INFO_BYTES, "thread info layout");
_Static_assert(offsetof(struct waste_thread_info, tid) == 8 &&
    offsetof(struct waste_thread_info, stack_low) == 16 &&
    offsetof(struct waste_thread_info, stack_pointer) == 32, "thread info offsets");

int waste_get_thread_info(uint64_t tid, struct waste_thread_info *info) {
    int status = waste_kernel_thread_info_v1(tid, info, sizeof(*info));
    if (status < 0) { errno = -status; return -1; }
    return 0;
}
#endif
