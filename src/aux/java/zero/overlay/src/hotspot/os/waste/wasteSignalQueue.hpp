/*
 * WASTE signal dispatch over the guest pthread/semaphore ABI.
 * Licensed under GPL version 2, as provided in the pinned OpenJDK LICENSE.
 */
#ifndef OS_WASTE_WASTESIGNALQUEUE_HPP
#define OS_WASTE_WASTESIGNALQUEUE_HPP

#include "runtime/atomic.hpp"
#include <signal.h>

// One Signal Dispatcher consumes notifications. Producers and caught handlers
// allocate nothing. Every counted occurrence owns one semaphore token, so
// consuming pending events cannot leave an accumulating backlog of stale wakes.
class WasteSignalQueue : public AllStatic {
 public:
  enum { signal_count = sizeof(sigset_t) * 8, exit_signal = signal_count + 1 };
  static int initialize();
  static int notify(int signal);
  static int take();

  // Install the VM's ordinary handlers; -Xrs preserves all dispositions.
  static int configure(bool reduced);
  static int set_mask(bool vm_thread, bool reduced, sigset_t* saved);
  static void* install_handler(int signal, void* handler);
  static void* user_handler();
  static int ignored(int signal);
};

#endif // OS_WASTE_WASTESIGNALQUEUE_HPP
