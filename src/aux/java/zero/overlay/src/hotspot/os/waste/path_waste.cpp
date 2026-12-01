/* Licensed under GPL version 2, as provided in the pinned OpenJDK LICENSE. */
#include "runtime/os.hpp"
#include <waste/process.h>

// The selected JVM is linked into the executable, not a separate native DSO.
// The kernel records the resolved guest image path across cwd/argv changes.
void os::jvm_path(char* buffer, jint length) {
  if (!buffer || length <= 0) return;
  if (waste_get_executable_path(buffer, static_cast<size_t>(length)) < 0)
    buffer[0] = '\0';
}
