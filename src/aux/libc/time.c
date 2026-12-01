/* time.c — Time conversion and formatting for the WASTE guest libc. */

#include "include/helper.h"
#include "include/thread-local.h"
#include "include/cancellation.h"
#include <errno.h>
#include <limits.h>
#include <stdio.h>

typedef struct { i64 tv_sec; i32 tv_nsec; i32 padding; } WasteTimespec;
#define WASTE_CLOCK_REALTIME 0
#define WASTE_CLOCK_MONOTONIC 1
#define WASTE_TIMER_ABSTIME 1
extern i32 clock_gettime(i32, WasteTimespec *);
struct timeval;

int utimes(const char *path, const struct timeval *times) {
  (void)path;
  (void)times;
  errno = ENOSYS;
  return -1;
}
extern i32 pselect(i32, void *, void *, void *, const WasteTimespec *, const void *);

/* Implement nanosleep via the engine's timed readiness wait. This keeps the
 * blocking operation resumable in the browser and interruptible by signals. */
static i32 nanosleep_impl(const WasteTimespec *requested, WasteTimespec *remaining) {
  if (!requested) { *__errno_location() = 14; return -1; }
  if (requested->tv_sec < 0 || requested->tv_nsec < 0 ||
      requested->tv_nsec >= 1000000000) {
    *__errno_location() = 22;
    return -1;
  }
  WasteTimespec started = {0}, finished = {0};
  int have_start = clock_gettime(WASTE_CLOCK_MONOTONIC, &started) == 0;
  if (remaining) *remaining = *requested;
  i32 status = pselect(0, 0, 0, 0, requested, 0);
  if (status == 0) {
    if (remaining) { remaining->tv_sec = 0; remaining->tv_nsec = 0; remaining->padding = 0; }
  } else if (remaining && *__errno_location() == EINTR && have_start &&
             clock_gettime(WASTE_CLOCK_MONOTONIC, &finished) == 0 &&
             finished.tv_sec >= started.tv_sec) {
    i64 elapsed_seconds = finished.tv_sec - started.tv_sec;
    i64 elapsed_nanoseconds = (i64)finished.tv_nsec - started.tv_nsec;
    if (elapsed_nanoseconds < 0) { elapsed_seconds--; elapsed_nanoseconds += 1000000000; }
    if (elapsed_seconds < 0 || elapsed_seconds > requested->tv_sec ||
        (elapsed_seconds == requested->tv_sec &&
         elapsed_nanoseconds >= requested->tv_nsec)) {
      remaining->tv_sec = 0; remaining->tv_nsec = 0; remaining->padding = 0;
    } else {
      remaining->tv_sec = requested->tv_sec - elapsed_seconds;
      remaining->tv_nsec = requested->tv_nsec - (i32)elapsed_nanoseconds;
      if (remaining->tv_nsec < 0) { remaining->tv_sec--; remaining->tv_nsec += 1000000000; }
      remaining->padding = 0;
    }
  }
  return status;
}
i32 nanosleep(const WasteTimespec *requested, WasteTimespec *remaining) {
  WASTE_CANCEL_POINT_BEGIN();
  i32 status = nanosleep_impl(requested, remaining);
  WASTE_CANCEL_POINT_END();
  return status;
}

/* clock_nanosleep shares the resumable nanosleep path. Its POSIX interface
 * returns an error number directly and supports only the runtime's two clocks. */
i32 clock_nanosleep(i32 clock_id, i32 flags,
                    const WasteTimespec *requested, WasteTimespec *remaining) {
  WASTE_CANCEL_POINT_BEGIN();
  if (!requested || (flags & ~WASTE_TIMER_ABSTIME) ||
      (clock_id != WASTE_CLOCK_REALTIME && clock_id != WASTE_CLOCK_MONOTONIC) ||
      requested->tv_nsec < 0 || requested->tv_nsec >= 1000000000 ||
      (!(flags & WASTE_TIMER_ABSTIME) && requested->tv_sec < 0)) {
    WASTE_CANCEL_POINT_END();
    return EINVAL;
  }
  if (!(flags & WASTE_TIMER_ABSTIME)) {
    i32 status = nanosleep(requested, remaining);
    i32 error = status < 0 ? *__errno_location() : 0;
    WASTE_CANCEL_POINT_END();
    return error;
  }
  WasteTimespec now = {0};
  if (clock_gettime(clock_id, &now) < 0) {
    i32 error = *__errno_location();
    WASTE_CANCEL_POINT_END();
    return error;
  }
  if (requested->tv_sec < now.tv_sec ||
      (requested->tv_sec == now.tv_sec && requested->tv_nsec <= now.tv_nsec)) {
    WASTE_CANCEL_POINT_END();
    return 0;
  }
  if (now.tv_sec < 0 && requested->tv_sec > LLONG_MAX + now.tv_sec) {
    WASTE_CANCEL_POINT_END();
    return EINVAL;
  }
  i64 seconds = requested->tv_sec - now.tv_sec;
  i64 nanoseconds = (i64)requested->tv_nsec - now.tv_nsec;
  if (nanoseconds < 0) { seconds--; nanoseconds += 1000000000; }
  if (seconds < 0) {
    WASTE_CANCEL_POINT_END();
    return EINVAL;
  }
  WasteTimespec relative = {seconds, (i32)nanoseconds, 0};
  i32 status = nanosleep(&relative, 0);
  i32 error = status < 0 ? *__errno_location() : 0;
  WASTE_CANCEL_POINT_END();
  return error;
}

/* Legacy POSIX microsecond sleep. Zero has no effect; larger intervals belong
 * in nanosleep. Propagate interruption through the existing timed wait. */
i32 usleep(u32 microseconds) {
  WASTE_CANCEL_POINT_BEGIN();
  i32 status = 0;
  if (microseconds >= 1000000) { *__errno_location() = 22; status = -1; }
  else if (microseconds) {
    const WasteTimespec requested = {0, (i32)(microseconds * 1000), 0};
    status = nanosleep(&requested, 0);
  }
  WASTE_CANCEL_POINT_END();
  return status;
}

/* POSIX sleep is a cancellation point through nanosleep. Measure elapsed
 * monotonic time so an unrelated caught signal returns a useful remaining
 * whole-second count even though the internal pselect adapter keeps an
 * absolute deadline rather than rewriting the caller's timeout. */
static unsigned int sleep_impl(unsigned int seconds) {
  if (!seconds) return 0;
  WasteTimespec start = {0}, finish = {0};
  int have_start = clock_gettime(1, &start) == 0;
  WasteTimespec requested = {(i64)seconds, 0, 0};
  if (nanosleep(&requested, 0) == 0) return 0;
  if (*__errno_location() != EINTR || !have_start ||
      clock_gettime(1, &finish) < 0) return seconds;
  i64 elapsed_seconds = finish.tv_sec - start.tv_sec;
  i64 elapsed_nanoseconds = (i64)finish.tv_nsec - start.tv_nsec;
  if (elapsed_nanoseconds < 0) { elapsed_seconds--; elapsed_nanoseconds += 1000000000; }
  if (elapsed_seconds < 0) return seconds;
  if (elapsed_seconds >= (i64)seconds) return 0;
  i64 remaining_seconds = (i64)seconds - elapsed_seconds;
  if (elapsed_nanoseconds > 0) remaining_seconds--;
  if (elapsed_nanoseconds > 0) return (unsigned int)remaining_seconds + 1;
  return (unsigned int)remaining_seconds;
}
unsigned int sleep(unsigned int seconds) {
  WASTE_CANCEL_POINT_BEGIN();
  unsigned int remaining = sleep_impl(seconds);
  WASTE_CANCEL_POINT_END();
  return remaining;
}

typedef struct WasteTm{i32 sec,min,hour,mday,mon,year,wday,yday,isdst;}WasteTm;
typedef struct WasteTimeval{i64 sec;i32 usec,padding;}WasteTimeval;
extern i32 waste_kernel_realtime_v1(i64 *seconds, i32 *nanoseconds)
  __attribute__((import_module("waste_kernel"), import_name("realtime_v1")));

i64 time(i64 *result) {
  i64 seconds = 0; i32 nanoseconds = 0;
  i32 status = waste_kernel_realtime_v1(&seconds, &nanoseconds);
  if(status < 0){*__errno_location()=-status;return -1;}
  if(result)*result=seconds;
  return seconds;
}

i32 gettimeofday(WasteTimeval *value, void *timezone) {
  i64 seconds = 0; i32 nanoseconds = 0;
  (void)timezone;
  if(!value){*__errno_location()=14;return -1;}
  i32 status=waste_kernel_realtime_v1(&seconds,&nanoseconds);
  if(status<0){*__errno_location()=-status;return -1;}
  value->sec=seconds;value->usec=nanoseconds/1000;value->padding=0;return 0;
}
i32 settimeofday(const WasteTimeval *value, const void *timezone) {
  (void)value;(void)timezone;*__errno_location()=1;return -1;
}
static WASTE_LIBC_THREAD_LOCAL WasteTm tm_value;
static i64 floor_div(i64 value, i64 divisor) {
  return value / divisor - (value % divisor < 0);
}
static i32 leap(i64 year) { return year%4==0 && (year%100!=0 || year%400==0); }
static const unsigned short month_start[12] = {0,31,59,90,120,151,181,212,243,273,304,334};

/* Gregorian dates repeat every 400 years. Start each era at 2000-01-01;
 * even extreme time_t inputs need at most 399 yearly steps, never a loop
 * proportional to the absolute year. Publish only a completely valid tm. */
static WasteTm *localtime_core(i64 timer, WasteTm *result) {
  i64 days=floor_div(timer,86400), rest=timer%86400;
  if(rest<0) rest+=86400;
  i64 relative=days-10957, era=floor_div(relative,146097);
  i64 year=2000+era*400, day=relative-era*146097;
  while(day >= (leap(year)?366:365)) day-=leap(year++)?366:365;
  i64 tm_year=year-1900;
  if(tm_year<INT_MIN || tm_year>INT_MAX){errno=EOVERFLOW;return NULL;}
  WasteTm value={0};
  value.hour=(i32)(rest/3600);value.min=(i32)((rest/60)%60);value.sec=(i32)(rest%60);
  value.wday=(i32)((days+4)%7);if(value.wday<0)value.wday+=7;
  value.year=(i32)tm_year;value.yday=(i32)day;
  static const unsigned char month_days[12]={31,28,31,30,31,30,31,31,30,31,30,31};
  i32 month=0;
  while(month<11){i32 n=month_days[month]+(month==1&&leap(year));if(day<n)break;day-=n;month++;}
  value.mon=month;value.mday=(i32)day+1;value.isdst=0;
  *result=value;return result;
}
WasteTm *localtime_r(const i64 *timer,WasteTm *result){
  if(!timer||!result){errno=EFAULT;return NULL;}
  return localtime_core(*timer,result);
}
WasteTm *localtime(const i64 *timer){return localtime_r(timer,&tm_value);}
WasteTm *gmtime(const i64 *timer){return localtime(timer);}
WasteTm *gmtime_r(const i64 *timer,WasteTm *result){return localtime_r(timer,result);}
WasteTm *localtime_rz(void *tz,const i64 *timer,WasteTm *result){(void)tz;return localtime_r(timer,result);}
void *tzalloc(const char *name){(void)name;return (void*)1;}
void tzfree(void *tz){(void)tz;}
void tzset(void){}
static i64 leap_days(i64 year){return floor_div(year,4)-floor_div(year,100)+floor_div(year,400);}
static i64 mktime_core(WasteTm *tm){
  if(!tm){errno=EFAULT;return -1;}
  i64 year=(i64)tm->year+1900+floor_div(tm->mon,12);
  i32 month=(i32)(tm->mon-floor_div(tm->mon,12)*12);
  i64 days=365*(year-1970)+leap_days(year-1)-leap_days(1969)+month_start[month];
  days+=(month>1&&leap(year))+(i64)tm->mday-1;
  i64 seconds=days*86400+(i64)tm->hour*3600+(i64)tm->min*60+tm->sec;
  WasteTm normalized;
  if(!localtime_core(seconds,&normalized))return -1;
  *tm=normalized;return seconds;
}
i64 mktime(WasteTm *tm){return mktime_core(tm);}
i64 mktime_z(void *tz,WasteTm *tm){(void)tz;return mktime_core(tm);}
static u32 strftime_core(char*out,u32 capacity,const char*format,const WasteTm*tm){
  static const char*abmon[12]={"Jan","Feb","Mar","Apr","May","Jun","Jul","Aug","Sep","Oct","Nov","Dec"};
  static const char*abday[7]={"Sun","Mon","Tue","Wed","Thu","Fri","Sat"};
  if(!capacity)return 0;
  if(!out||!format||!tm){errno=EFAULT;return 0;}
  u32 n=0;
  for(u32 i=0;format[i];i++){
    if(format[i]!='%'){if(n==capacity-1)return 0;out[n++]=format[i];continue;}
    char c=format[++i], fragment[32];
    if(!c)return 0;
    i32 unpadded=c=='-';
    if(unpadded){c=format[++i];if(!c)return 0;}
    const char *text=fragment;
    i32 count;
    if(c=='Y')count=snprintf(fragment,sizeof(fragment),unpadded?"%lld":"%04lld",(i64)tm->year+1900);
    else if(c=='m'||c=='d'||c=='H'||c=='M'||c=='S'||c=='e'){
      i32 value=c=='m'?tm->mon:c=='d'||c=='e'?tm->mday:c=='H'?tm->hour:c=='M'?tm->min:tm->sec;
      i32 low=c=='d'||c=='e'?1:0;
      i32 high=c=='m'?11:c=='d'||c=='e'?31:c=='H'?23:c=='M'?59:60;
      if(value<low||value>high){errno=EINVAL;return 0;}
      if(c=='m')value++;
      count=snprintf(fragment,sizeof(fragment),unpadded?"%d":c=='e'?"%2d":"%02d",value);
    }
    else if(c=='b'||c=='h'){
      if(tm->mon<0||tm->mon>11){errno=EINVAL;return 0;}
      text=abmon[tm->mon];count=3;
    }
    else if(c=='a'){
      if(tm->wday<0||tm->wday>6){errno=EINVAL;return 0;}
      text=abday[tm->wday];count=3;
    }
    else if(c=='Z'){text="UTC";count=3;}
    else if(c=='z'){text="+0000";count=5;}
    else if(c=='%'){text="%";count=1;}
    else return 0;
    if(count<0||(u32)count>capacity-1-n)return 0;
    for(i32 at=0;at<count;at++)out[n++]=text[at];
  }
  out[n]=0;return n;
}
u32 strftime(char*out,u32 capacity,const char*format,const WasteTm*tm){return strftime_core(out,capacity,format,tm);}
u32 strftime_z(void*tz,char*out,u32 capacity,const char*format,const WasteTm*tm){(void)tz;return strftime_core(out,capacity,format,tm);}
