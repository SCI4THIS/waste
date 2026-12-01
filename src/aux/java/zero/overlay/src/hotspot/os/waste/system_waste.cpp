/* Licensed under GPL version 2, as provided in the pinned OpenJDK LICENSE. */
#include "runtime/os.hpp"
#include "gc/shared/gc_globals.hpp"
#include <unistd.h>

// HotSpot's own temporary files use the system directory, not java.io.tmpdir.
const char* os::get_temp_directory() { return "/tmp"; }

int os::active_processor_count() {
  if (ActiveProcessorCount > 0) return ActiveProcessorCount;
  long count = sysconf(_SC_NPROCESSORS_ONLN);
  // The WASTE provider guarantees a positive count for this selector.
  if (count <= 0) __builtin_trap();
  return static_cast<int>(count);
}
