#include "runtime/os.hpp"
#include "runtime/globals.hpp"
#include "os_posix.hpp"
#include "signals_waste.hpp"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <unistd.h>
#include <errno.h>
#include <stdarg.h>

// Observe startup ordering and errors without linking the whole VM. The
// descriptor and exit-registration paths below use the actual guest libc.
bool UseNUMA = false, UseNUMAInterleaving = false, UseThreadPriorities = false;
bool MaxFDLimit = true, PerfAllowAtExitRegistration = false;
static int stage, signals_result, stack_result, warnings, exit_mode;
static int fault_mode, query_calls, set_calls, warning_kind, warning_errno;
extern "C" int __real_getrlimit(int, struct rlimit *);
extern "C" int __real_setrlimit(int, const struct rlimit *);
extern "C" int __wrap_getrlimit(int resource, struct rlimit *limits) {
  if (!fault_mode) return __real_getrlimit(resource, limits);
  query_calls++;
  if (fault_mode == 1 || (fault_mode == 3 && query_calls == 2)) {
    errno = fault_mode == 1 ? EPERM : EIO;
    return -1;
  }
  limits->rlim_cur = query_calls == 1 || fault_mode == 4 ? 8 : 32;
  limits->rlim_max = 32;
  if (fault_mode == 5 && query_calls == 2)
    limits->rlim_cur = limits->rlim_max = 16;
  return 0;
}
extern "C" int __wrap_setrlimit(int resource, const struct rlimit *limits) {
  if (!fault_mode) return __real_setrlimit(resource, limits);
  set_calls++;
  if (fault_mode == 2) { errno = EACCES; return -1; }
  return resource == RLIMIT_NOFILE && limits->rlim_cur == 32 && limits->rlim_max == 32 ? 0 : -1;
}
void os::Posix::init_2() { stage = stage * 10 + 1; }
int PosixSignals::init() { stage = stage * 10 + 2; return signals_result; }
jint os::set_minimum_stack_sizes() { stage = stage * 10 + 3; return stack_result; }
void warning(const char *format, ...) {
  ++warnings;
  warning_kind = strstr(format, "query") ? 1 : strstr(format, "raise") ? 2 :
    strstr(format, "verify") ? 3 : strstr(format, "did not reach") ? 4 : 0;
  if (warning_kind && warning_kind != 4) {
    va_list args;
    va_start(args, format); warning_errno = va_arg(args, int); va_end(args);
  }
}
void perfMemory_exit() { if (exit_mode) (void)::write(1, "DONE", 4); }
static int invoke() { stage = 0; return os::init_2(); }
int main(int argc, char** argv) {
  if (argc > 1 && !strcmp(argv[1], "exit")) {
    exit_mode = 1;
    PerfAllowAtExitRegistration = true;
    if (invoke() || stage != 123) return 90;
    (void)::write(1, "STRT", 4);
    ::exit(0);
  }
  uint32_t r[66] = {}; unsigned n = 0;
  UseNUMA = true; r[n++] = invoke(); r[n++] = stage; r[n++] = warnings;
  UseNUMA = false; UseNUMAInterleaving = true;
  r[n++] = invoke(); r[n++] = stage; r[n++] = warnings;
  UseNUMAInterleaving = false; UseThreadPriorities = true;
  r[n++] = invoke(); r[n++] = stage; r[n++] = warnings;
  UseThreadPriorities = false; signals_result = JNI_ERR;
  r[n++] = invoke(); r[n++] = stage;
  signals_result = JNI_OK; stack_result = JNI_ERR;
  r[n++] = invoke(); r[n++] = stage;
  stack_result = JNI_OK;
  struct rlimit original, lowered, observed;
  r[n++] = getrlimit(RLIMIT_NOFILE, &original);
  lowered = original; lowered.rlim_cur = 8;
  r[n++] = setrlimit(RLIMIT_NOFILE, &lowered);
  r[n++] = invoke(); r[n++] = stage;
  r[n++] = getrlimit(RLIMIT_NOFILE, &observed);
  r[n++] = observed.rlim_cur == original.rlim_max && observed.rlim_max == original.rlim_max;
  r[n++] = setrlimit(RLIMIT_NOFILE, &lowered);
  MaxFDLimit = false;
  r[n++] = invoke(); r[n++] = stage;
  r[n++] = getrlimit(RLIMIT_NOFILE, &observed);
  r[n++] = observed.rlim_cur == 8 && observed.rlim_max == original.rlim_max;
  if (setrlimit(RLIMIT_NOFILE, &original)) return 91;
  MaxFDLimit = true;
  for (int mode = 1; mode <= 7; mode++) {
    fault_mode = mode == 7 ? 0 : mode;
    MaxFDLimit = mode != 6;
    query_calls = set_calls = warning_kind = warning_errno = 0;
    r[n++] = invoke(); r[n++] = stage;
    r[n++] = query_calls; r[n++] = set_calls;
    r[n++] = warning_kind; r[n++] = warning_errno;
  }
  return write(1, r, n * 4) == ssize_t(n * 4) ? 0 : 92;
}
