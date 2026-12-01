#ifndef WASTE_THREAD_H
#define WASTE_THREAD_H

#include <stdint.h>
#include <stddef.h>
#include <waste/abi/thread.h>
#include <waste/abi/availability.h>

struct waste_thread_info {
    uint32_t version, flags;
    uint64_t tid;
    void *stack_low, *stack_high, *guard_low;
    size_t guard_bytes;
    void *stack_pointer;
    uint32_t reserved;
};

#ifdef WASTE_SHARED_MEMORY_V1
#define WASTE_THREAD_INFO_API
#else
#define WASTE_THREAD_INFO_API WASTE_UNAVAILABLE("Thread metadata requires the shared-v1 guest profile")
#endif
#ifdef __cplusplus
extern "C" {
#endif
/* Query a live thread in the current guest process; zero selects the caller.
 * The bounds exclude TLS and the guard. The stack pointer is sampled at this
 * query (or saved for a nonselected peer). No native/host stack is exposed.
 * Return zero preserving errno, or -1 with errno and unchanged output. A
 * thread without an engine-owned stack reports ENOSYS; dead IDs report ESRCH.
 * INITIAL identifies the initial thread of the current executable image. */
int waste_get_thread_info(uint64_t tid, struct waste_thread_info *info) WASTE_THREAD_INFO_API;
#ifdef __cplusplus
}
#endif
#undef WASTE_THREAD_INFO_API
#endif
