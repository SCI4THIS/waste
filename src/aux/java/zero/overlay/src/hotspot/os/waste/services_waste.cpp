/* Licensed under GPL version 2, as provided in the pinned OpenJDK LICENSE. */
#include "precompiled.hpp"
#include "runtime/os.hpp"
#include "utilities/ostream.hpp"
#include "utilities/globalDefinitions.hpp"
#include <stdint.h>
#include <stdio.h>
#include <string.h>

// A guest address is a linear-memory offset, not a native code address.
bool os::address_is_in_vm(address) { return false; }
bool os::find(address, outputStream*) { return false; }

char* os::non_memory_address_word() {
  // Zero uses this only as an oop sentinel; it is never dereferenced.
  return reinterpret_cast<char*>(static_cast<uintptr_t>(-1));
}

// WASTE presents one guest memory domain and does not expose host topology.
size_t os::numa_get_groups_num() { return 1; }

void os::get_summary_cpu_info(char* buffer, size_t length) {
  if (buffer && length) snprintf(buffer, length, "wasm32 Zero interpreter");
}

void os::get_summary_os_info(char* buffer, size_t length) {
  if (buffer && length) snprintf(buffer, length, "WASTE guest runtime");
}

void os::pd_print_cpu_info(outputStream* stream, char*, size_t) {
  stream->print_cr("WASTE WebAssembly guest; Zero interpreter");
}

void os::print_os_info(outputStream* stream) {
  char summary[128];
  get_summary_os_info(summary, sizeof(summary));
  stream->print_cr("WASTE guest OS: %s", summary);
  stream->print_cr("Java execution backend: WebAssembly Zero interpreter");
}

void os::print_memory_info(outputStream* stream) {
  physical_memory_size_type total = physical_memory();
  physical_memory_size_type available = 0;
  if (free_memory(available)) {
    stream->print_cr("Guest resident-page budget: " UINT64_FORMAT
                     " bytes total, " UINT64_FORMAT " bytes remaining",
                     (uint64_t)total, (uint64_t)available);
  } else {
    stream->print_cr("Guest resident-page budget: unavailable");
  }
}

void os::print_dll_info(outputStream* stream) {
  stream->print_cr("Guest modules are WebAssembly modules; native address maps are unavailable.");
}

int os::get_core_path(char* buffer, size_t length) {
  if (buffer && length) buffer[0] = '\0';
  // The WASTE engine reports guest faults; it does not emit host core files.
  return -1;
}

bool os::start_debugging(char* buffer, int length) {
  if (buffer && length > 0) {
    size_t used = strnlen(buffer, (size_t)length);
    if (used < (size_t)length)
      snprintf(buffer + used, (size_t)length - used,
               "\nWASTE does not provide host debugger attachment.\n");
  }
  return false;
}

bool os::is_thread_cpu_time_supported() { return false; }
jlong os::current_thread_cpu_time() { return -1; }
jlong os::thread_cpu_time(Thread*) { return -1; }
jlong os::current_thread_cpu_time(bool) { return -1; }
jlong os::thread_cpu_time(Thread*, bool) { return -1; }

int os::loadavg(double[], int) {
  // There is no guest load-average provider; never substitute host telemetry.
  return -1;
}

void os::set_native_thread_name(const char*) {
  // Naming is a diagnostic hint and is not exposed by the current pthread ABI.
}

int os::java_to_os_priority[CriticalPriority + 1] = {};

OSReturn os::set_native_priority(Thread*, int) {
  // Java priorities remain advisory. WASTE rejects enabling OS scheduling
  // priority policy, so ordinary Java priority changes have no host effect.
  return OS_OK;
}

OSReturn os::get_native_priority(const Thread*, int* priority) {
  if (!priority) return OS_ERR;
  *priority = 0;
  return OS_OK;
}
