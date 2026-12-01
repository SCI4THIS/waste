#ifndef WASTE_ABI_WAIT_H
#define WASTE_ABI_WAIT_H

/* wait_word_v1 uses absolute unsigned nanoseconds in the selected clock.
 * NONE requires a zero deadline and waits indefinitely. These selectors are
 * private ABI values, independent of POSIX clockid_t and host clock IDs. */
#define WASTE_WAIT_CLOCK_NONE 0
#define WASTE_WAIT_CLOCK_MONOTONIC 1
#define WASTE_WAIT_CLOCK_REALTIME 2

#endif
