#include "runtime/os.hpp"
#include "runtime/osInfo.hpp"
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-variable"
#pragma clang diagnostic ignored "-Wunused-private-field"
#include "os_posix.inline.hpp"
#pragma clang diagnostic pop
#include <dlfcn.h>
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

// VM-global logging/error machinery is not linked by this isolated probe.
// The actual OS bootstrap, POSIX initialization, monitor and libc are linked.
int os::_processor_count = 0;
os::PageSizes os::_page_sizes;
void os::PageSizes::add(size_t value) { _v |= value; }
const char* os::strerror(int value) { return ::strerror(value); }
[[noreturn]] void report_vm_error(const char*, int, const char*, const char*, ...) { ::abort(); }
[[noreturn]] void report_fatal(VMErrorType, const char*, int, const char*, ...) { ::abort(); }
static unsigned warnings;
void warning(const char*, ...) { ++warnings; }
extern "C" void* probe_log_ctor(void*, void*, int, int, int, int, int)
    __asm__("_ZN9LogTagSetC1EPFmPcmEN6LogTag4typeES4_S4_S4_S4_");
extern "C" void* probe_log_ctor(void* object, void*, int, int, int, int, int) { return object; }
struct Shared { PlatformMonitor* monitor; bool done; };
static void* worker(void* value) {
  Shared* shared = static_cast<Shared*>(value);
  shared->monitor->lock();
  shared->done = true;
  shared->monitor->notify();
  shared->monitor->unlock();
  return reinterpret_cast<void*>(42);
}
int main() {
  uint32_t r[10] = {};
  os::init();
  r[0] = OSInfo::vm_page_size(); r[1] = os::processor_count();
  r[2] = dlsym(RTLD_DEFAULT, "pthread_condattr_setclock") != nullptr;
  r[3] = warnings;
  r[4] = os::elapsed_counter() >= 0;
  PlatformMonitor monitor;
  monitor.lock();
  r[5] = monitor.wait(2);
  Shared shared{&monitor, false};
  pthread_t tid;
  r[6] = pthread_create(&tid, nullptr, worker, &shared);
  while (!shared.done) {
    if (monitor.wait(5000) != OS_OK) { monitor.unlock(); return 3; }
  }
  monitor.unlock();
  void* result = nullptr;
  r[7] = pthread_join(tid, &result); r[8] = uintptr_t(result); r[9] = shared.done;
  return write(1, r, sizeof(r)) == sizeof(r) ? 0 : 1;
}
