#ifndef WASTE_SYS_RESOURCE_H
#define WASTE_SYS_RESOURCE_H

#include <sys/types.h>
#include <sys/time.h>
#include <waste/abi/resource.h>

typedef unsigned long long rlim_t;
#define RLIM_INFINITY ((rlim_t)-1)
struct rlimit { rlim_t rlim_cur; rlim_t rlim_max; };
/* Wasm32 time64 timestamps and 32-bit counters; never a host struct rusage. */
struct rusage {
  struct timeval ru_utime, ru_stime;
  long ru_maxrss, ru_ixrss, ru_idrss, ru_isrss;
  long ru_minflt, ru_majflt, ru_nswap, ru_inblock, ru_oublock;
  long ru_msgsnd, ru_msgrcv, ru_nsignals, ru_nvcsw, ru_nivcsw;
};

#define RLIMIT_CPU WASTE_RLIMIT_CPU
#define RLIMIT_FSIZE WASTE_RLIMIT_FSIZE
#define RLIMIT_DATA WASTE_RLIMIT_DATA
#define RLIMIT_STACK WASTE_RLIMIT_STACK
#define RLIMIT_CORE WASTE_RLIMIT_CORE
#define RLIMIT_RSS WASTE_RLIMIT_RSS
#define RLIMIT_NPROC WASTE_RLIMIT_NPROC
#define RLIMIT_NOFILE WASTE_RLIMIT_NOFILE
#define RLIMIT_AS WASTE_RLIMIT_AS
#define RUSAGE_SELF WASTE_RUSAGE_SELF
#define RUSAGE_CHILDREN WASTE_RUSAGE_CHILDREN

#ifdef __cplusplus
extern "C" {
#endif
/* NOFILE, NPROC, STACK, FSIZE, DATA, AS, RSS and CORE are enforced
 * process-owned limits: CORE defaults to 0/0 because core files are never
 * produced and raising its maximum fails EPERM. CPU returns ENOSYS because
 * guest CPU accounting is unavailable; unknown selectors return EINVAL
 * without accessing the buffer. */
int getrlimit(int, struct rlimit *);
int setrlimit(int, const struct rlimit *);
/* CPU accounting is unavailable: valid selectors return -1/ENOSYS without
 * reading or writing the output; invalid selectors return -1/EINVAL. */
int getrusage(int, struct rusage *);
#ifdef __cplusplus
}
#endif

#endif
