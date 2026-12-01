#ifndef WASTE_SYS_TIMES_H
#define WASTE_SYS_TIMES_H

#include <time.h>

struct tms {
  clock_t tms_utime;
  clock_t tms_stime;
  clock_t tms_cutime;
  clock_t tms_cstime;
};

#ifdef __cplusplus
extern "C" {
#endif
/* Guest CPU accounting is unavailable: -1/ENOSYS, output unchanged. */
clock_t times(struct tms *);
#ifdef __cplusplus
}
#endif

#endif
