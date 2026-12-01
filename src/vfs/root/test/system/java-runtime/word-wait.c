/* Public libc wrapper observations; WAST owns all expected values. */
#include <waste/wait.h>
#include <errno.h>
#include <stdint.h>
#include <time.h>
#include <unistd.h>

static volatile uint32_t word = 7;
static int32_t observations[14];

int main(void) {
    errno = 2468;
    observations[0] = waste_wait_word(&word, 8, WASTE_WAIT_CLOCK_NONE, 0);
    observations[1] = waste_wake_word(&word, UINT32_MAX);
    observations[2] = waste_wait_word(&word, 7, WASTE_WAIT_CLOCK_MONOTONIC, 0);
    observations[3] = waste_wait_word((volatile uint32_t *)((uintptr_t)&word + 1), 7, WASTE_WAIT_CLOCK_NONE, 0);
    observations[4] = waste_wake_word((volatile uint32_t *)((uintptr_t)&word + 1), 0);
    observations[5] = waste_wait_word(&word, 7, 99, 0);
    observations[6] = waste_wait_word(&word, 7, WASTE_WAIT_CLOCK_NONE, 1);
    observations[7] = waste_wait_word((volatile uint32_t *)(uintptr_t)0xfffffffc, 0, WASTE_WAIT_CLOCK_NONE, 0);
    observations[8] = waste_wake_word((volatile uint32_t *)(uintptr_t)0xfffffffc, 1);
    observations[9] = errno;
    struct timespec now;
    observations[10] = clock_gettime(CLOCK_MONOTONIC, &now);
    if (!observations[10]) {
        uint64_t deadline = (uint64_t)now.tv_sec * UINT64_C(1000000000) + now.tv_nsec + UINT64_C(1000000);
        observations[11] = waste_wait_word(&word, 7, WASTE_WAIT_CLOCK_MONOTONIC, deadline);
    }
    observations[12] = errno;
    observations[13] = word;
    return write(1, observations, sizeof(observations)) == (ssize_t)sizeof(observations) ? 0 : 1;
}
