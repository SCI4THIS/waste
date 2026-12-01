/* Cooperative guest scheduling across both libc memory profiles. */
#include <errno.h>
#include <sched.h>

extern int waste_kernel_sched_yield_v1(void)
  __attribute__((import_module("waste_kernel"), import_name("sched_yield_v1")));

int sched_yield(void) {
  int status = waste_kernel_sched_yield_v1();
  if (status < 0) { errno = -status; return -1; }
  return status;
}
