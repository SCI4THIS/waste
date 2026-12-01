#ifndef WASTE_WASTE_MEMORY_H
#define WASTE_WASTE_MEMORY_H

#include <stdint.h>
#include <waste/abi/memory.h>

/* Counts are aggregate resident 64 KiB pages retained by this session.
 * When ACCOUNTED is clear, all counts are zero and the runtime does not
 * expose a resident-memory budget; zero then does not mean zero usage. */
struct waste_memory_budget {
    uint32_t version, flags;
    uint64_t limit_pages, used_pages, peak_pages;
};

#ifdef __cplusplus
extern "C" {
#endif

/* Inspect four bytes in this process's guest address space without a fatal
 * memory trap. Unaligned and address-zero sources are valid when readable.
 * Copy the complete word on success, preserving errno. Return -1 with errno
 * on failure and leave the output unchanged. This cannot inspect host or
 * another process's memory and cannot resume a faulting instruction. */
int waste_probe_read32(const void *source, uint32_t *output);

/* Write a coherent session budget snapshot, preserving errno on success.
 * Return -1/errno on failure and leave the destination bytes unchanged. */
int waste_get_memory_budget(struct waste_memory_budget *output);

#ifdef __cplusplus
}
#endif
#endif
