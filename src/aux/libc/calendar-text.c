/* UTC date strings and fixed-locale wide calendar formatting. */
#include "include/thread-local.h"
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <wchar.h>

static WASTE_LIBC_THREAD_LOCAL char date_string[26];

char *asctime_r(const struct tm *value, char *output) {
  static const char weekdays[7][4] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
  static const char months[12][4] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
  if (!value || !output) { errno = EFAULT; return NULL; }
  int64_t year = (int64_t)value->tm_year + 1900;
  if (year < 0 || year > 9999) { errno = EOVERFLOW; return NULL; }
  if (value->tm_wday < 0 || value->tm_wday > 6 || value->tm_mon < 0 || value->tm_mon > 11 ||
      value->tm_mday < 1 || value->tm_mday > 31 || value->tm_hour < 0 || value->tm_hour > 23 ||
      value->tm_min < 0 || value->tm_min > 59 || value->tm_sec < 0 || value->tm_sec > 60) {
    errno = EINVAL; return NULL;
  }
  char candidate[26];
  int size = snprintf(candidate, sizeof(candidate), "%s %s %2d %02d:%02d:%02d %d\n",
      weekdays[value->tm_wday], months[value->tm_mon], value->tm_mday,
      value->tm_hour, value->tm_min, value->tm_sec, (int)year);
  if (size < 0 || size >= (int)sizeof(candidate)) { errno = EOVERFLOW; return NULL; }
  memcpy(output, candidate, (size_t)size + 1);
  return output;
}

char *asctime(const struct tm *value) { return asctime_r(value, date_string); }

char *ctime_r(const time_t *timer, char *output) {
  if (!timer || !output) { errno = EFAULT; return NULL; }
  struct tm value;
  return localtime_r(timer, &value) ? asctime_r(&value, output) : NULL;
}

char *ctime(const time_t *timer) { return ctime_r(timer, date_string); }

size_t wcsftime(wchar_t *output, size_t capacity, const wchar_t *format, const struct tm *value) {
  if (!capacity) return 0;
  if (!output || !format || !value) { errno = EFAULT; return 0; }
  size_t used = 0;
  for (size_t at = 0; format[at]; at++) {
    if (format[at] != L'%') {
      if (used == capacity - 1) return 0;
      output[used++] = format[at];
      continue;
    }
    /* All supported fixed-locale conversions have at most 11 ASCII bytes.
     * Delegate each directive to strftime so narrow/wide semantics agree;
     * wide literal text is copied without narrowing or heap allocation. */
    char token[4] = {'%', 0, 0, 0}, text[32];
    wchar_t directive = format[++at];
    if (!directive || (unsigned)directive > 127) return 0;
    token[1] = (char)directive;
    if (directive == L'E' || directive == L'O' || directive == L'-') {
      directive = format[++at];
      if (!directive || (unsigned)directive > 127) return 0;
      token[2] = (char)directive;
    }
    size_t count = strftime(text, sizeof(text), token, value);
    if (!count || count > capacity - 1 - used) return 0;
    for (size_t i = 0; i < count; i++) output[used++] = (unsigned char)text[i];
  }
  output[used] = 0;
  return used;
}
