#ifndef WASTE_LIBC_THREAD_LOCAL_H
#define WASTE_LIBC_THREAD_LOCAL_H

/* Legacy modules have one execution context. Shared-v1 uses the verified
 * per-module compiler TLS template, initialized for every admitted thread. */
#ifdef WASTE_SHARED_MEMORY_V1
#define WASTE_LIBC_THREAD_LOCAL _Thread_local
#else
#define WASTE_LIBC_THREAD_LOCAL
#endif

#endif
