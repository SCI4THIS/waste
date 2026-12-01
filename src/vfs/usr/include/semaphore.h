#ifndef WASTE_SEMAPHORE_H
#define WASTE_SEMAPHORE_H

#include <stdint.h>
#include <time.h>
#include <waste/abi/availability.h>

/* Shared-v1 ABI: token count and active slow waiters in one atomic word.
 * Process-private unnamed semaphores only. Do not copy a live object. */
typedef struct { uint64_t _state, _reserved[3]; } sem_t;
#define SEM_VALUE_MAX 2147483647
#define SEM_FAILED ((sem_t *)-1)

#ifdef __cplusplus
extern "C" {
#endif
#ifdef WASTE_SHARED_MEMORY_V1
#define WASTE_SEMAPHORE_API
#else
#define WASTE_SEMAPHORE_API WASTE_UNAVAILABLE("Semaphores require shared-v1")
#endif
int sem_init(sem_t *, int, unsigned int) WASTE_SEMAPHORE_API;
int sem_destroy(sem_t *) WASTE_SEMAPHORE_API;
int sem_post(sem_t *) WASTE_SEMAPHORE_API;
int sem_wait(sem_t *) WASTE_SEMAPHORE_API;
int sem_trywait(sem_t *) WASTE_SEMAPHORE_API;
int sem_timedwait(sem_t *, const struct timespec *) WASTE_SEMAPHORE_API;
int sem_getvalue(sem_t *, int *) WASTE_SEMAPHORE_API;
#undef WASTE_SEMAPHORE_API
sem_t *sem_open(const char *, int, ...) WASTE_UNAVAILABLE("Named semaphores have no WASTE runtime provider");
int sem_close(sem_t *) WASTE_UNAVAILABLE("Named semaphores have no WASTE runtime provider");
int sem_unlink(const char *) WASTE_UNAVAILABLE("Named semaphores have no WASTE runtime provider");
#ifdef __cplusplus
}
#endif
#endif
