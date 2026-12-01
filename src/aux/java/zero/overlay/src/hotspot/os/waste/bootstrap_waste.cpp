/* Licensed under GPL version 2, as provided in the pinned OpenJDK LICENSE. */
#include "runtime/os.hpp"
#include "runtime/osInfo.hpp"
#include "os_posix.hpp"
#include <limits.h>
#include <stdlib.h>
#include <unistd.h>

// Called before command-line parsing and before normal VM logging is ready.
void os::init() {
  long page_size = sysconf(_SC_PAGESIZE);
  long processors = sysconf(_SC_NPROCESSORS_CONF);
  if (page_size <= 0 || (page_size & (page_size - 1)) != 0 ||
      processors <= 0 || processors > INT_MAX) {
    static const char message[] = "WASTE: invalid guest page size or processor count\n";
    (void)::write(2, message, sizeof(message) - 1);
    ::abort();
  }
  OSInfo::set_vm_page_size(static_cast<size_t>(page_size));
  OSInfo::set_vm_allocation_granularity(static_cast<size_t>(page_size));
  _page_sizes.add(static_cast<size_t>(page_size));
  set_processor_count(static_cast<int>(processors));
  // Initializes pthread attributes, PlatformMutex and monotonic time origin.
  Posix::init();
}
