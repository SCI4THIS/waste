/* Licensed under GPL version 2, as provided in the pinned OpenJDK LICENSE. */
#include "runtime/os.hpp"
#include "runtime/globals.hpp"
#include "runtime/perfMemory.hpp"
#include "os_posix.hpp"
#include "signals_waste.hpp"
#include <errno.h>
#include <stdlib.h>
#include <sys/resource.h>

static void waste_perf_memory_exit() { perfMemory_exit(); }

// Called after command-line parsing, when VM logging is available.
jint os::init_2() {
  DEBUG_ONLY(os::set_mutex_init_done();)
  Posix::init_2();

  // These choices require capabilities the guest kernel does not expose.
  // Fail an explicit request instead of silently claiming it took effect.
  if (UseNUMA || UseNUMAInterleaving) {
    warning("WASTE does not support NUMA allocation policy");
    return JNI_ERR;
  }
  if (UseThreadPriorities) {
    warning("WASTE does not support native thread priorities");
    return JNI_ERR;
  }
  if (PosixSignals::init() != JNI_OK) return JNI_ERR;
  if (set_minimum_stack_sizes() != JNI_OK) return JNI_ERR;

  if (MaxFDLimit) {
    struct rlimit limits;
    if (::getrlimit(RLIMIT_NOFILE, &limits) != 0) {
      int failure = errno;
      warning("WASTE could not query the descriptor limit (errno %d)", failure);
      return JNI_ERR;
    } else {
      limits.rlim_cur = limits.rlim_max;
      if (::setrlimit(RLIMIT_NOFILE, &limits) != 0) {
        int failure = errno;
        warning("WASTE could not raise the descriptor limit (errno %d)", failure);
        return JNI_ERR;
      }
      struct rlimit verified;
      if (::getrlimit(RLIMIT_NOFILE, &verified) != 0) {
        int failure = errno;
        warning("WASTE could not verify the descriptor limit (errno %d)", failure);
        return JNI_ERR;
      }
      if (verified.rlim_cur != limits.rlim_max ||
          verified.rlim_max != limits.rlim_max) {
        warning("WASTE descriptor limit did not reach its requested maximum");
        return JNI_ERR;
      }
    }
  }
  if (PerfAllowAtExitRegistration && ::atexit(waste_perf_memory_exit) != 0)
    warning("WASTE could not register performance-data cleanup");
  return JNI_OK;
}
