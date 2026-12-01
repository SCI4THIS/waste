#ifndef WASTE_LIBC_FORK_ADMISSION_H
#define WASTE_LIBC_FORK_ADMISSION_H

#include "callback-admission.h"

/* Protect provisional registry storage from allocation through publication
 * and retirement. Acquire outside mutation scopes; release before a foreign
 * callback, cancellation point or blocking I/O. Once owners already exclude
 * fork, so use the shared admission helper's existing bypass. */
static inline int __waste_fork_admission_enter(void) {
#ifdef WASTE_SHARED_MEMORY_V1
    return __waste_callback_admission_enter();
#else
    return 0;
#endif
}
static inline void __waste_fork_admission_leave(int token) {
#ifdef WASTE_SHARED_MEMORY_V1
    __waste_callback_admission_leave(token);
#else
    (void)token;
#endif
}

#endif
