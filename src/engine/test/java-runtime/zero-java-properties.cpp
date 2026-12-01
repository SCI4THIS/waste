#include "runtime/arguments.hpp"
#include "runtime/java.hpp"
#include "runtime/os.hpp"
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

// Isolated property storage and boot-path observer; actual WASTE discovery,
// property initialization, guest VFS and environment providers are linked.
PathString::PathString(const char* value) : _value(nullptr) { if (value) set_value(value); }
PathString::~PathString() { ::free(_value); }
bool PathString::set_value(const char* value, AllocFailType) {
  char* copy = value ? ::strdup(value) : nullptr;
  if (value && !copy) return false;
  ::free(_value); _value = copy; return true;
}
SystemProperty::SystemProperty(const char* key, const char* value, bool writeable, bool internal)
  : PathString(value), _key(const_cast<char*>(key)), _next(nullptr), _internal(internal), _writeable(writeable) {}
static SystemProperty home_property("java.home", nullptr, true),
    dll_property("sun.boot.library.path", nullptr, true),
    library_property("java.library.path", nullptr, true);
SystemProperty* Arguments::_java_home = &home_property;
SystemProperty* Arguments::_sun_boot_library_path = &dll_property;
SystemProperty* Arguments::_java_library_path = &library_property;
char* Arguments::_ext_dirs = nullptr;
static char* last_ext;
char* os::strdup_check_oom(const char* text, MEMFLAGS) { return last_ext = ::strdup(text); }
static int failures, boot_calls, fail_boot, correct_boot_order;
static const char* last_error;
void vm_exit_during_initialization(const char* error, const char*) { ++failures; last_error = error; }
bool os::set_boot_path(char file_sep, char path_sep) {
  ++boot_calls;
  const char* h = Arguments::get_java_home(); const char* d = Arguments::get_dll_dir();
  correct_boot_order = h && d && file_sep == '/' && path_sep == ':';
  return !fail_boot;
}
static uint32_t rows[40]; static unsigned n;
static void put(int value) { rows[n++] = uint32_t(value); }
static bool directory(const char* path) { return !mkdir(path, 0755) || errno == EEXIST; }
static bool touch(const char* path) {
  int fd = open(path, O_CREAT | O_WRONLY, 0644); return fd >= 0 && !close(fd);
}
static bool equal(const char* actual, const char* expected) { return actual && !strcmp(actual, expected); }
static bool defaults() {
  return equal(home_property.value(), "/usr/lib/jvm/waste-openjdk-21") &&
      equal(dll_property.value(), "/usr/lib/jvm/waste-openjdk-21/lib");
}
int main(int argc, char** argv) {
  if (argc > 1 && !strcmp(argv[1], "reloc")) {
    unsetenv("WASTE_JAVA_HOME"); unsetenv("LD_LIBRARY_PATH");
    os::init_system_properties_values();
    return !failures && equal(home_property.value(), "/tmp/jdkR") &&
      equal(dll_property.value(), "/tmp/jdkR/lib") && boot_calls == 1
      ? 7 : 9;
  }
  bool had_jvm_dir = !access("/usr/lib/jvm", F_OK);
  bool had_default = !access("/usr/lib/jvm/waste-openjdk-21", F_OK);
  bool had_default_lib = !access("/usr/lib/jvm/waste-openjdk-21/lib", F_OK);
  bool had_default_modules = !access("/usr/lib/jvm/waste-openjdk-21/lib/modules", F_OK);
  bool had_root_modules = !access("/lib/modules", F_OK);
  setenv("WASTE_JAVA_HOME", "/tmp/waste-java-home-missing", 1); unsetenv("LD_LIBRARY_PATH");
  os::init_system_properties_values();
  put(failures); put(boot_calls); put(home_property.value() == nullptr);
  put(equal(last_error, "Cannot find a valid WASTE Java runtime image"));
  if (!directory("/usr/lib/jvm") || !directory("/usr/lib/jvm/waste-openjdk-21") ||
      !directory("/usr/lib/jvm/waste-openjdk-21/lib") ||
      !touch("/usr/lib/jvm/waste-openjdk-21/lib/modules") ||
      !directory("/tmp/jdkR") || !directory("/tmp/jdkR/bin") ||
      !directory("/tmp/jdkR/lib") || !touch("/tmp/jdkR/lib/modules") ||
      !directory("/tmp/jdkB") || !directory("/tmp/jdkB/modules") ||
      !directory("/tmp/jdkB/modules/java.base") || symlink("/tmp/jdkB", "/tmp/jdk-alias")) return 90;
  unsetenv("WASTE_JAVA_HOME");
  os::init_system_properties_values();
  put(failures); put(boot_calls); put(correct_boot_order); put(defaults());
  put(equal(library_property.value(), "/usr/lib/waste/shared-v1:/lib/waste/shared-v1"));
  put(equal(last_ext, "/usr/lib/jvm/waste-openjdk-21/lib/ext:/usr/java/packages/lib/ext"));
  setenv("WASTE_JAVA_HOME", "/tmp/jdk-alias", 1);
  setenv("LD_LIBRARY_PATH", "/custom:/second", 1);
  os::init_system_properties_values();
  put(failures); put(boot_calls); put(equal(home_property.value(), "/tmp/jdkB"));
  put(equal(dll_property.value(), "/tmp/jdkB/lib"));
  put(equal(library_property.value(), "/custom:/second:/usr/lib/waste/shared-v1:/lib/waste/shared-v1"));
  put(equal(last_ext, "/tmp/jdkB/lib/ext:/usr/java/packages/lib/ext"));
  setenv("WASTE_JAVA_HOME", "relative", 1);
  os::init_system_properties_values();
  put(failures); put(boot_calls); put(equal(home_property.value(), "/tmp/jdkB"));
  put(equal(last_error, "Cannot find a valid WASTE Java runtime image"));
  setenv("WASTE_JAVA_HOME", "/tmp/jdkB", 1); setenv("LD_LIBRARY_PATH", "", 1);
  os::init_system_properties_values();
  put(failures); put(boot_calls);
  put(equal(library_property.value(), ":/usr/lib/waste/shared-v1:/lib/waste/shared-v1"));
  fail_boot = 1; os::init_system_properties_values();
  put(failures); put(boot_calls); put(equal(last_error, "Failed setting boot class path")); fail_boot = 0;
  if (!touch("/lib/modules")) return 92;
  setenv("WASTE_JAVA_HOME", "/", 1); os::init_system_properties_values();
  put(failures); put(boot_calls); put(equal(home_property.value(), "/"));
  put(equal(dll_property.value(), "/lib"));
  put(equal(last_ext, "/lib/ext:/usr/java/packages/lib/ext"));
  unsetenv("WASTE_JAVA_HOME"); unsetenv("LD_LIBRARY_PATH");
  int linked = link("/tmp/java-props.wasm", "/tmp/jdkR/bin/java");
  put(linked); put(chdir("/"));
  pid_t child = fork();
  if (!child) {
    char* args[] = {const_cast<char*>("unrelated"), const_cast<char*>("reloc"), nullptr};
    execv("/tmp/jdkR/bin/java", args); _exit(99);
  }
  int status = -1; put(child > 0 && waitpid(child, &status, 0) == child); put(status);
  if (!linked) unlink("/tmp/jdkR/bin/java");
  unlink("/tmp/jdk-alias");
  if (!had_root_modules) unlink("/lib/modules");
  if (!had_default_modules) unlink("/usr/lib/jvm/waste-openjdk-21/lib/modules");
  if (!had_default_lib) rmdir("/usr/lib/jvm/waste-openjdk-21/lib");
  if (!had_default) rmdir("/usr/lib/jvm/waste-openjdk-21");
  if (!had_jvm_dir) rmdir("/usr/lib/jvm");
  return write(1, rows, n * 4) == ssize_t(n * 4) ? 0 : 91;
}
