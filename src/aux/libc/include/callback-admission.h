#ifndef WASTE_LIBC_CALLBACK_ADMISSION_H
#define WASTE_LIBC_CALLBACK_ADMISSION_H
/* Private guest lock for callback lease acquisition/publication and fork.
 * Acquire outside mutation scopes; never hold it across foreign callbacks. */
#ifdef WASTE_SHARED_MEMORY_V1
#include <pthread.h>
/* Return a stack-owned token: a once initializer is already protected by the
 * kernel fork barrier, while other callers hold the guest mutex. */
int __waste_callback_admission_enter(void);
void __waste_callback_admission_leave(int);
void __waste_callback_admission_after_fork(pthread_t);
#endif
#endif
