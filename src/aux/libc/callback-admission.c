#ifdef WASTE_SHARED_MEMORY_V1
#include "include/callback-admission.h"
static pthread_mutex_t admissions_mutex = {._type = PTHREAD_MUTEX_RECURSIVE};
extern void __waste_mutex_after_fork(pthread_mutex_t *, pthread_t)
    __attribute__((visibility("hidden")));
extern int once_owned(void)
    __attribute__((import_module("waste_kernel"), import_name("once_owned_v1")));
int __waste_callback_admission_enter(void) {
    int protected = once_owned();
    if (protected < 0) __builtin_trap();
    /* Fork cannot snapshot until this initializer returns. Do not wait on a
     * fork owner that is itself waiting for our nested initializer to drain. */
    if (protected) return 0;
    if (pthread_mutex_lock(&admissions_mutex)) __builtin_trap();
    return 1;
}
void __waste_callback_admission_leave(int token) {
    if (token != 0 && token != 1) __builtin_trap();
    if (token && pthread_mutex_unlock(&admissions_mutex)) __builtin_trap();
}
void __waste_callback_admission_after_fork(pthread_t survivor) {
    __waste_mutex_after_fork(&admissions_mutex, survivor);
}
#endif
