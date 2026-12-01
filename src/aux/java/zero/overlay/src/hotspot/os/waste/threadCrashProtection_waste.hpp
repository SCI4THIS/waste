/* Licensed under GPL version 2, as provided in the pinned OpenJDK LICENSE. */
#ifndef OS_WASTE_THREADCRASHPROTECTION_WASTE_HPP
#define OS_WASTE_THREADCRASHPROTECTION_WASTE_HPP

#include "memory/allStatic.hpp"

#if INCLUDE_JFR
#error WASTE does not support the JFR asynchronous sampler or native crash recovery
#endif

class Thread;

// Only the disabled JFR sampler creates crash-protected callbacks upstream.
// Keep the invariant query used by general lock/allocation assertions, without
// exposing a callable API that could run a sampler without crash protection.
class ThreadCrashProtection : public AllStatic {
 public:
  static bool is_crash_protected(Thread*) { return false; }
};

#endif // OS_WASTE_THREADCRASHPROTECTION_WASTE_HPP
