/* Licensed under GPL version 2, as provided in the pinned OpenJDK LICENSE. */
#include "precompiled.hpp"
#include "jvm_io.h"
#include "runtime/os.hpp"
#include "utilities/vmError.hpp"
#include "wasteErrorSignals.hpp"

static void waste_crash_handler(int signal) {
  int status = WasteErrorSignals::unblock();
  if (status) jio_fprintf(stderr, "WASTE error signal unblock failed (%d)\n", -status);
  // A raised guest signal has no native fault PC or register context. Memory
  // probing uses the explicit checked-read API, never signal-based longjmp.
  VMError::report_and_die(nullptr, signal, nullptr, nullptr, nullptr);
}

int waste_initialize_error_signals() {
  return WasteErrorSignals::install(waste_crash_handler);
}

void VMError::reporting_started() { WasteErrorSignals::reporting_started(); }

void VMError::interrupt_reporting_thread() {
  // The watchdog addresses one guest pthread, not an OS/host thread ID.
  (void)WasteErrorSignals::interrupt_reporter();
}

const void* VMError::crash_handler_address = CAST_FROM_FN_PTR(void*, waste_crash_handler);

void VMError::install_secondary_signal_handler() {
  int status = waste_initialize_error_signals();
  if (status) jio_fprintf(stderr, "WASTE error signal installation failed (%d)\n", -status);
}

void VMError::check_failing_cds_access(outputStream*, const void*) {
#if INCLUDE_CDS
#error WASTE CDS access diagnostics require a target fault-metadata adapter
#endif
}
