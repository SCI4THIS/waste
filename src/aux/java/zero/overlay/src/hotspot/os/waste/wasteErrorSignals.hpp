/* Licensed under GPL version 2, as provided in the pinned OpenJDK LICENSE. */
#ifndef OS_WASTE_WASTEERRORSIGNALS_HPP
#define OS_WASTE_WASTEERRORSIGNALS_HPP

#include "runtime/atomic.hpp"
#include <pthread.h>
#include <signal.h>

// Ordinary guest signals only. Evaluator memory faults are separate execution
// results; this interface neither invents register contexts nor recovers them.
class WasteErrorSignals : public AllStatic {
 public:
  static int install(sighandler_t handler);
  static int unblock();
  static void reporting_started();
  static int interrupt_reporter();
};

// Defined by the VM-facing adapter; initial setup and secondary error handling
// install the same one-argument entry, without a native siginfo/ucontext ABI.
int waste_initialize_error_signals();

#endif
