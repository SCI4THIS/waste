#ifndef WASTE_TIME_H
#define WASTE_TIME_H

#include <waste/abi/availability.h>

#include <sys/types.h>
#include <stddef.h>

typedef long clock_t;
typedef int clockid_t;
typedef void *timezone_t;

/* Supported read-only clock IDs; no POSIX timer capability is implied. */
#define CLOCK_REALTIME 0
#define CLOCK_MONOTONIC 1
#define TIMER_ABSTIME 1

struct tm {
  int tm_sec;
  int tm_min;
  int tm_hour;
  int tm_mday;
  int tm_mon;
  int tm_year;
  int tm_wday;
  int tm_yday;
  int tm_isdst;
};

struct timespec {
  time_t tv_sec;
  long tv_nsec;
};

#define TIME_UTC 1
#ifdef __cplusplus
extern "C" {
#endif
static inline int timespec_getres(struct timespec *resolution, int base)
{
  if (base != TIME_UTC)
    return 0;
  if (resolution) {
    resolution->tv_sec = 1;
    resolution->tv_nsec = 0;
  }
  return base;
}

time_t time(time_t *);
int clock_gettime(clockid_t, struct timespec *);
clock_t clock(void) WASTE_UNAVAILABLE("No WASTE runtime provider; declaration only, not a supported guest capability");
int nanosleep(const struct timespec *, struct timespec *);
int clock_nanosleep(clockid_t, int, const struct timespec *, struct timespec *);
struct tm *gmtime(const time_t *);
struct tm *gmtime_r(const time_t *, struct tm *);
struct tm *localtime(const time_t *);
struct tm *localtime_r(const time_t *, struct tm *);
char *asctime(const struct tm *);
char *asctime_r(const struct tm *, char *);
char *ctime(const time_t *);
char *ctime_r(const time_t *, char *);
struct tm *localtime_rz(timezone_t, const time_t *, struct tm *);
time_t mktime_z(timezone_t, struct tm *);
time_t mktime(struct tm *);
void tzset(void);
double difftime(time_t, time_t) WASTE_UNAVAILABLE("No WASTE runtime provider; declaration only, not a supported guest capability");
timezone_t tzalloc(const char *);
void tzfree(timezone_t);
size_t strftime_z(timezone_t, char *, size_t, const char *, const struct tm *);
size_t strftime(char *, size_t, const char *, const struct tm *);

#ifdef __cplusplus
}
#endif
#endif
