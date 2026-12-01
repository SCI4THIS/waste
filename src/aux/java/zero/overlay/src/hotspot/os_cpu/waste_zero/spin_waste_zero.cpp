/* Licensed under GPL version 2, as provided in the pinned OpenJDK LICENSE. */
#include <errno.h>
#include <sched.h>

extern "C" int SpinPause() {
  int saved = errno;
  // A CPU pause is a hint, not a memory-ordering primitive. Give the guest
  // scheduler a handoff where suspension is allowed. Synchronous callbacks
  // can refuse that handoff with ENOSYS; the hint still preserves errno.
  (void)sched_yield();
  errno = saved;
  return 0;
}
