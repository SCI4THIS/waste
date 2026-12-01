#ifndef WASTE_LIBC_CANCELLATION_H
#define WASTE_LIBC_CANCELLATION_H

#ifdef WASTE_SHARED_MEMORY_V1
extern int waste_kernel_thread_cancel_wait_v1(int)
    __attribute__((import_module("waste_kernel"), import_name("thread_cancel_wait_v1")));
extern void pthread_testcancel(void);
static inline void waste_cancel_wait_set(int active) {
    if (waste_kernel_thread_cancel_wait_v1(active) < 0) __builtin_trap();
}
#define WASTE_CANCEL_POINT_BEGIN() do { pthread_testcancel(); waste_cancel_wait_set(1); } while (0)
#define WASTE_CANCEL_POINT_END() do { waste_cancel_wait_set(0); pthread_testcancel(); } while (0)
/* Return a committed resource to the caller without delivering a request
 * which arrived after admission. It remains pending for the next point. */
#define WASTE_CANCEL_POINT_COMMIT() waste_cancel_wait_set(0)
#else
#define WASTE_CANCEL_POINT_BEGIN() ((void)0)
#define WASTE_CANCEL_POINT_END() ((void)0)
#define WASTE_CANCEL_POINT_COMMIT() ((void)0)
#endif

#endif
