#ifndef WASTE_WAIT_H
#define WASTE_WAIT_H

#include <stdint.h>
#include <waste/abi/wait.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Engine word waits for libc synchronization, not POSIX cancellation points.
 * Return 0 for a wake, -EAGAIN for a mismatch, -ETIMEDOUT for an expired
 * deadline, -EINTR after a caught signal, or another negative error number.
 * No errno changes. The aligned word must remain readable; mapping removal
 * completes the old wait with -EFAULT even if the address is reused.
 * Wake returns the number selected, without transferring lock ownership.
 * These calls also work on unshared Wasm memories. Session cancellation is a
 * runtime interruption, never a fabricated return from either function. */
int waste_wait_word(volatile uint32_t *, uint32_t, int, uint64_t);
int waste_wake_word(volatile uint32_t *, uint32_t);

#ifdef __cplusplus
}
#endif
#endif
