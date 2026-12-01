/* Observe exact mixed-signature table calls through a real guest DSO. */
#include <errno.h>
#include <stdint.h>
#include <unistd.h>

typedef int (*java_probe_callback)(int, long long);
static unsigned calls;

#ifdef __cplusplus
extern "C"
#endif
double java_probe_mixed(int a, long long b, float c, double d,
                        uint32_t *observations, java_probe_callback callback) {
    volatile uint32_t cookie = 12345;
    int *saved_errno = __errno_location();
    observations[11] = (uint32_t)usleep(1000);
    observations[12] = (uint32_t)callback(7, b);
    observations[13] = (uint32_t)usleep(1000);
    observations[10] = cookie;
    observations[14] = saved_errno == __errno_location();
#ifdef WASTE_SHARED_MEMORY_V1
    observations[15] = __atomic_add_fetch(&calls, 1, __ATOMIC_SEQ_CST);
#else
    observations[15] = ++calls;
#endif
    observations[19] = (uint32_t)(uintptr_t)&cookie;
    observations[20] = (uint32_t)(uintptr_t)__errno_location();
    return (double)a + (double)(b >> 32) + (double)(uint32_t)b + (double)c + d;
}
