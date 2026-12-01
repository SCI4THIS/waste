#include "runtime/arguments.hpp"
#include "runtime/os.hpp"
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

// Real HotSpot os::set_boot_path and POSIX os::stat are linked. The test
// supplies VM-global property storage, heap allocation and logging scaffolding.
PathString::PathString(const char* value) : _value(value ? ::strdup(value) : nullptr) {}
PathString::~PathString() { ::free(_value); }
bool PathString::set_value(const char* value, AllocFailType) {
  char* copy = value ? ::strdup(value) : nullptr;
  if (value && !copy) return false;
  ::free(_value); _value = copy; return true;
}
SystemProperty::SystemProperty(const char* key, const char* value, bool writeable, bool internal)
  : PathString(value), _key(const_cast<char*>(key)), _next(nullptr), _internal(internal), _writeable(writeable) {}
static SystemProperty home_property("java.home", nullptr, true);
static PathString boot_property(nullptr);
SystemProperty* Arguments::_java_home = &home_property;
PathString* Arguments::_boot_class_path = &boot_property;
bool Arguments::_has_jimage = false;
char* AllocateHeap(size_t size, MEMFLAGS, AllocFailType) { return static_cast<char*>(::malloc(size)); }
void FreeHeap(void* value) { ::free(value); }
[[noreturn]] void report_vm_out_of_memory(const char*, int, size_t, VMErrorType, const char*, ...) { ::abort(); }
extern "C" void* probe_log_ctor(void*, void*, int, int, int, int, int)
    __asm__("_ZN9LogTagSetC1EPFmPcmEN6LogTag4typeES4_S4_S4_S4_");
extern "C" void* probe_log_ctor(void* object, void*, int, int, int, int, int) { return object; }
extern "C" bool hotspot_set_boot_path(char, char) __asm__("_ZN2os13set_boot_pathEcc");
static uint32_t rows[14]; static unsigned n;
static void put(int value) { rows[n++] = uint32_t(value); }
static bool equal(const char* a, const char* b) { return a && !strcmp(a, b); }
int main() {
  char home[80], lib[96], modules[112], exploded[96], base[112];
  if (snprintf(home, sizeof(home), "/tmp/waste-java-boot-%u", unsigned(getpid())) < 0) return 90;
  snprintf(lib, sizeof(lib), "%s/lib", home);
  snprintf(modules, sizeof(modules), "%s/modules", lib);
  snprintf(exploded, sizeof(exploded), "%s/modules", home);
  snprintf(base, sizeof(base), "%s/java.base", exploded);
  if (mkdir(home, 0755)) return 91;
  Arguments::set_java_home(home);
  put(hotspot_set_boot_path('/', ':')); put(Arguments::get_boot_class_path() == nullptr);
  put(mkdir(lib, 0755));
  int fd = open(modules, O_CREAT | O_WRONLY | O_EXCL, 0644);
  put(fd >= 0); put(fd >= 0 ? close(fd) : -1);
  put(hotspot_set_boot_path('/', ':'));
  put(equal(Arguments::get_boot_class_path(), modules)); put(Arguments::has_jimage());
  put(unlink(modules)); put(mkdir(exploded, 0755)); put(mkdir(base, 0755));
  put(hotspot_set_boot_path('/', ':'));
  put(equal(Arguments::get_boot_class_path(), base)); put(!Arguments::has_jimage());
  if (rmdir(base) || rmdir(exploded) || rmdir(lib) || rmdir(home)) return 92;
  return write(1, rows, n * 4) == ssize_t(n * 4) ? 0 : 93;
}
