/* Guest configuration queries, including live process resource limits. */
#include <errno.h>
#include <limits.h>
#include <unistd.h>
#include <sys/uio.h>
#include <waste/process.h>
#include <waste/memory.h>
#include <waste/abi/credentials.h>
#include <waste/abi/mqueue.h>
#include <waste/abi/aio.h>
#ifdef WASTE_SHARED_MEMORY_V1
#include <semaphore.h>
#include <pthread.h>
#endif

long sysconf(int name) {
  switch (name) {
  case _SC_ARG_MAX: {
    struct waste_exec_limits limits;
    if (waste_get_exec_limits(&limits) != 0) return -1;
    return limits.max_bytes;
  }
  case _SC_PAGESIZE:
    return getpagesize();
  case _SC_NPROCESSORS_CONF:
  case _SC_NPROCESSORS_ONLN:
    /* One engine worker schedules a session's guest processes and threads.
     * This is the guest execution capacity, not a host CPU inventory. */
    return 1;
  case _SC_PHYS_PAGES:
  case _SC_AVPHYS_PAGES: {
    struct waste_memory_budget budget;
    if (waste_get_memory_budget(&budget) != 0) return -1;
    if (!(budget.flags & WASTE_MEMORY_BUDGET_ACCOUNTED)) return 0;
    uint64_t pages = name == _SC_PHYS_PAGES ? budget.limit_pages :
        (budget.used_pages < budget.limit_pages ?
         budget.limit_pages - budget.used_pages : 0);
    return pages > (uint64_t)LONG_MAX ? LONG_MAX : (long)pages;
  }
  case _SC_CLK_TCK:
    /* No process CPU tick counter is supplied by either guest runtime. */
    errno = ENOSYS;
    return -1;
  case _SC_NGROUPS_MAX:
    return WASTE_SUPPLEMENTARY_GROUP_MAX;
  case _SC_OPEN_MAX:
    return getdtablesize();
  case _SC_IOV_MAX:
    return IOV_MAX;
  case _SC_MQ_OPEN_MAX:
    return WASTE_MQ_MAX;
  case _SC_MQ_PRIO_MAX:
    return WASTE_MQ_PRIO_MAX;
  case _SC_AIO_MAX:
  case _SC_AIO_LISTIO_MAX:
    return WASTE_AIO_MAX;
  case _SC_AIO_PRIO_DELTA_MAX:
    return 0;
  case _SC_GETPW_R_SIZE_MAX:
    /* Configured account strings have no fixed size limit. POSIX permits an
     * indeterminate limit: -1 without changing errno. Callers can grow their
     * buffer after ERANGE; LLVM starts with its own fallback capacity. */
    return -1;
  case _SC_GETGR_R_SIZE_MAX:
    return -1;
#ifdef WASTE_SHARED_MEMORY_V1
  case _SC_THREAD_KEYS_MAX:
    return PTHREAD_KEYS_MAX;
  case _SC_THREAD_DESTRUCTOR_ITERATIONS:
    return PTHREAD_DESTRUCTOR_ITERATIONS;
  case _SC_THREAD_STACK_MIN:
    return WASTE_THREAD_STACK_MIN;
  case _SC_THREAD_THREADS_MAX:
    return WASTE_THREAD_MAX;
  case _SC_SEM_VALUE_MAX:
    return SEM_VALUE_MAX;
  case _SC_SEM_NSEMS_MAX:
    /* Unnamed objects use guest-owned storage, with no separate object quota. */
    return -1;
#endif
  default:
    errno = EINVAL;
    return -1;
  }
}
