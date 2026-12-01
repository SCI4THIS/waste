/* Process-owned limits, enforced by the selected engine kernel. */

#include <sys/resource.h>
#include <unistd.h>
#include <errno.h>
#include <stdint.h>
#include <stddef.h>

_Static_assert(sizeof(struct rlimit)==WASTE_RLIMIT_BYTES,"guest rlimit size");
_Static_assert(offsetof(struct rlimit,rlim_max)==WASTE_RLIMIT_MAX_OFFSET,"guest rlimit offsets");
extern int waste_kernel_getrlimit_v1(int,struct rlimit *)
  __attribute__((import_module("waste_kernel"),import_name("getrlimit_v1")));
extern int waste_kernel_setrlimit_v1(int,const struct rlimit *)
  __attribute__((import_module("waste_kernel"),import_name("setrlimit_v1")));
extern int waste_kernel_setdtablesize_v1(int64_t)
  __attribute__((import_module("waste_kernel"),import_name("setdtablesize_v1")));
static int rlimit_result(int status) {
  if(status<0){errno=-status;return -1;}
  return status;
}
int getrlimit(int resource, struct rlimit *out) {
  return rlimit_result(waste_kernel_getrlimit_v1(resource,out));
}
int setrlimit(int resource, const struct rlimit *in) {
  return rlimit_result(waste_kernel_setrlimit_v1(resource,in));
}
int getdtablesize(void) {
  struct rlimit limit;
  return getrlimit(RLIMIT_NOFILE,&limit) ? -1 : (int)limit.rlim_cur;
}
/* Retained private compatibility spelling; success now actually changes the
 * soft limit and returns it, preserving the hard limit. */
int setdtablesize(int64_t size) {
  return rlimit_result(waste_kernel_setdtablesize_v1(size));
}
int getrusage(int who, struct rusage *usage) {
  /* The runtimes supply wall/deadline clocks, not guest CPU accounting.
   * Do not fabricate usage or touch a buffer for an unsupported operation. */
  (void)usage;
  errno = who == RUSAGE_SELF || who == RUSAGE_CHILDREN ? ENOSYS : EINVAL;
  return -1;
}
