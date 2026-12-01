/* Licensed under GPL version 2, as provided in the pinned OpenJDK LICENSE. */
#ifndef OS_WASTE_SIGNALS_WASTE_HPP
#define OS_WASTE_SIGNALS_WASTE_HPP

#include "memory/allStatic.hpp"
#include "utilities/globalDefinitions.hpp"

class Thread;
class outputStream;

// WASTE exposes one-argument signal handlers. There are no native register
// contexts, signal-stack rewriting or asynchronous profiler suspension APIs.
class PosixSignals : public AllStatic {
 public:
  static int init();
  static bool is_sig_ignored(int signal);
  static void hotspot_sigmask(Thread* thread);
  static void print_signal_handler(outputStream* st, int signal, char* buf, size_t size);
  static void* install_generic_signal_handler(int signal, void* handler);
  static void* user_handler();
  static void unblock_error_signals();
};

#endif // OS_WASTE_SIGNALS_WASTE_HPP
