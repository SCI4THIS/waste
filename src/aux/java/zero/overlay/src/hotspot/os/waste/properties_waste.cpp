/* Licensed under GPL version 2, as provided in the pinned OpenJDK LICENSE. */
#include "runtime/arguments.hpp"
#include "runtime/java.hpp"
#include "runtime/os.hpp"
#include "javaHome_waste.hpp"
#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <waste/process.h>

void os::init_system_properties_values() {
  const char* requested = ::getenv("WASTE_JAVA_HOME");
  char executable[PATH_MAX];
  const char* executable_path = nullptr;
  if (!requested) {
    if (waste_get_executable_path(executable, sizeof(executable)) >= 0) {
      executable_path = executable;
    } else if (errno != ENOENT) {
      vm_exit_during_initialization("Cannot determine the WASTE JVM executable path");
      return;
    }
  }
  char home[PATH_MAX];
  if (waste_java_home_resolve(requested, executable_path, home, sizeof(home))) {
    vm_exit_during_initialization("Cannot find a valid WASTE Java runtime image");
    return;
  }
  char libdir[PATH_MAX];
  int length = ::snprintf(libdir, sizeof(libdir), "%s%s", home,
                          !::strcmp(home, "/") ? "lib" : "/lib");
  if (length < 0 || static_cast<size_t>(length) >= sizeof(libdir)) {
    vm_exit_during_initialization("WASTE Java runtime library path is too long");
    return;
  }
  Arguments::set_java_home(home);
  Arguments::set_dll_dir(libdir);
  if (!set_boot_path('/', ':')) {
    vm_exit_during_initialization("Failed setting boot class path");
    return;
  }
  // Keep guest-native shared-v1 search paths distinct from legacy providers.
  static const char defaults[] = "/usr/lib/waste/shared-v1:/lib/waste/shared-v1";
  const char* user = ::getenv("LD_LIBRARY_PATH");
  size_t user_length = user ? ::strlen(user) : 0;
  if (user_length > SIZE_MAX - sizeof(defaults) - 1) {
    vm_exit_during_initialization("WASTE Java library path is too long");
    return;
  }
  size_t bytes = user_length + (user ? 1 : 0) + sizeof(defaults);
  char* library_path = static_cast<char*>(::malloc(bytes));
  if (!library_path) {
    vm_exit_during_initialization("Cannot allocate WASTE Java library path");
    return;
  }
  ::snprintf(library_path, bytes, "%s%s%s", user ? user : "", user ? ":" : "", defaults);
  Arguments::set_library_path(library_path);
  ::free(library_path);
  char ext[PATH_MAX + sizeof("/lib/ext:/usr/java/packages/lib/ext")];
  length = ::snprintf(ext, sizeof(ext), "%s%s:/usr/java/packages/lib/ext", home,
                      !::strcmp(home, "/") ? "lib/ext" : "/lib/ext");
  if (length < 0 || static_cast<size_t>(length) >= sizeof(ext)) {
    vm_exit_during_initialization("WASTE Java extension path is too long");
    return;
  }
  Arguments::set_ext_dirs(ext);
}
