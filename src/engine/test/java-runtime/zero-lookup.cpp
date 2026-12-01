/* Public dynamic lookup observations; canonical WAST owns expected values. */
#include "runtime/atomic.hpp"
#include <dlfcn.h>
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <stdint.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include "../../../vfs/root/test/system/java-runtime/lookup-scope.h"
#include "../../../vfs/root/test/system/java-runtime/lookup-relocation.h"
#include "../../../vfs/root/test/system/java-runtime/lookup-group.h"

extern "C" __attribute__((export_name("root_marker"))) int root_marker(void) { return 42; }
static uint32_t rows[92 + LOOKUP_SCOPE_WORDS];
static volatile unsigned ready, go;
static struct Observer { unsigned index, flags, consumed, value, error; } observers[2];
static struct LoaderCaller { void* handle; int (*add)(int); unsigned value; } loader_callers[2];
static void* observe(void* data) {
  Observer* observer = static_cast<Observer*>(data);
  errno = 60 + observer->index;
  observer->flags = dlsym(RTLD_DEFAULT, "lookup_absent_thread") == nullptr;
  Atomic::inc(&ready);
  while (!Atomic::load_acquire(&go)) if (sched_yield()) return reinterpret_cast<void*>(1);
  observer->consumed = dlerror() != nullptr;
  observer->consumed += dlerror() == nullptr;
  auto marker = reinterpret_cast<int(*)()>(dlsym(RTLD_DEFAULT, "root_marker"));
  observer->value = marker ? marker() : 0;
  observer->error = errno;
  return nullptr;
}
static void* load_library(void* data) {
  auto* caller = static_cast<LoaderCaller*>(data);
  Atomic::inc(&ready);
  while (!Atomic::load_acquire(&go)) if (sched_yield()) return reinterpret_cast<void*>(1);
  caller->handle = dlopen("/tmp/java-zero-lookup.so.wasm", RTLD_NOW | RTLD_LOCAL);
  caller->add = caller->handle ? reinterpret_cast<int(*)(int)>(dlsym(caller->handle, "lookup_add")) : nullptr;
  caller->value = caller->add ? static_cast<unsigned>(caller->add(5)) : 0;
  return nullptr;
}
int main(int argc, char** argv) {
  if (argc > 1 && !strcmp(argv[1], "group")) {
    uint32_t group[LOOKUP_GROUP_WORDS] = {0};
    lookup_group_observe(group);
    return write(1, group, sizeof(group)) == sizeof(group) ? 0 : 97;
  }
  if (argc > 1 && !strcmp(argv[1], "relocation")) {
    uint32_t relocation[LOOKUP_RELOCATION_WORDS] = {0};
    lookup_relocation_observe(relocation);
    return write(1, relocation, sizeof(relocation)) == sizeof(relocation) ? 0 : 97;
  }
  if (argc > 1 && !strcmp(argv[1], "global-order")) {
    lookup_scope_order(rows);
    return write(1, rows, LOOKUP_ORDER_WORDS * sizeof(*rows)) == LOOKUP_ORDER_WORDS * sizeof(*rows) ? 0 : 97;
  }
  if (argc > 1 && !strcmp(argv[1], "promotion")) {
    lookup_scope_promotion(rows);
    return write(1, rows, LOOKUP_PROMOTION_WORDS * sizeof(*rows)) == LOOKUP_PROMOTION_WORDS * sizeof(*rows) ? 0 : 97;
  }
  rows[0] = dlerror() == nullptr; errno = 77;
  auto marker = reinterpret_cast<int(*)()>(dlsym(RTLD_DEFAULT, "root_marker"));
  rows[1] = marker != nullptr; rows[2] = marker ? marker() : 0; rows[3] = errno;
  rows[4] = marker == reinterpret_cast<int(*)()>(dlsym(RTLD_DEFAULT, "root_marker"));
  auto clock = reinterpret_cast<int(*)(pthread_condattr_t*, clockid_t)>(dlsym(RTLD_DEFAULT, "pthread_condattr_setclock"));
  rows[5] = clock != nullptr;
  pthread_condattr_t attr;
  rows[6] = pthread_condattr_init(&attr); rows[7] = clock ? clock(&attr, CLOCK_MONOTONIC) : -1;
  clockid_t selected = -1; rows[8] = pthread_condattr_getclock(&attr, &selected); rows[9] = selected;
  rows[10] = pthread_condattr_destroy(&attr);
  void* process = dlopen(nullptr, RTLD_LAZY); rows[11] = process != nullptr;
  rows[12] = dlsym(process, "root_marker") == reinterpret_cast<void*>(marker);
  rows[13] = dlerror() == nullptr;
  void* library = dlopen("/tmp/java-zero-lookup.so.wasm", RTLD_NOW | RTLD_GLOBAL);
  rows[14] = library != nullptr; if (!library || !process) return 90;
  auto add = reinterpret_cast<int(*)(int)>(dlsym(library, "lookup_add"));
  rows[15] = add != nullptr; rows[16] = add ? add(5) : 0;
  rows[17] = dlsym(RTLD_DEFAULT, "lookup_add") == reinterpret_cast<void*>(add);
  auto shadow = reinterpret_cast<int(*)()>(dlsym(library, "root_marker"));
  rows[18] = shadow ? shadow() : 0;
  rows[19] = reinterpret_cast<int(*)()>(dlsym(RTLD_DEFAULT, "root_marker"))();
  int* value = static_cast<int*>(dlsym(library, "lookup_data"));
  rows[20] = value != nullptr; if (!value) return 91;
  rows[21] = *value; rows[22] = dlsym(RTLD_DEFAULT, "lookup_data") == value;
  *value = 55; rows[23] = add(5); rows[24] = errno;
  rows[64] = dlsym(library, "lookup_tls") == nullptr; rows[65] = dlerror() != nullptr;
  rows[66] = dlsym(RTLD_DEFAULT, "lookup_tls") == nullptr; rows[67] = dlerror() != nullptr;
  rows[68] = dlsym(library, "lookup_hidden") == nullptr; rows[69] = dlerror() != nullptr;
  rows[70] = dlsym(RTLD_DEFAULT, "lookup_hidden") == nullptr; rows[71] = dlerror() != nullptr;
  void* dependent = dlopen("/tmp/java-zero-lookup-dependent.so.wasm", RTLD_NOW | RTLD_LOCAL);
  rows[72] = dependent != nullptr;
  auto dependent_value = reinterpret_cast<int(*)()>(dlsym(dependent, "dependent_value"));
  rows[73] = dependent_value && dependent_value() == 73;
  rows[74] = dlsym(RTLD_DEFAULT, "dependent_value") == nullptr && dlerror() != nullptr;
  rows[75] = dependent && dlclose(dependent) == 0;
  pthread_t threads[2]; observers[0].index = 0; observers[1].index = 1;
  for (unsigned i = 0; i < 2; i++) {
    rows[25 + i] = pthread_create(&threads[i], nullptr, observe, &observers[i]);
    if (rows[25 + i]) return 92;
  }
  while (Atomic::load_acquire(&ready) != 2) if (sched_yield()) return 93;
  rows[27] = dlerror() == nullptr; Atomic::release_store(&go, 1u);
  rows[28] = pthread_join(threads[0], nullptr); rows[29] = pthread_join(threads[1], nullptr);
  for (unsigned i = 0; i < 2; i++) {
    rows[30 + i] = observers[i].flags; rows[32 + i] = observers[i].consumed;
    rows[34 + i] = observers[i].value; rows[36 + i] = observers[i].error;
  }
  pid_t child = fork(); if (child < 0) return 94;
  if (!child) {
    auto inherited = reinterpret_cast<int(*)(int)>(dlsym(library, "lookup_add"));
    int* copied = static_cast<int*>(dlsym(library, "lookup_data"));
    int status = !inherited || inherited != add || copied != value || *copied != 55;
    if (!status) { *copied = 71; status = inherited(5) != 76; }
    status |= dlclose(process) != 0;
    _exit(status);
  }
  int status = -1;
  rows[38] = waitpid(child, &status, 0) == child; rows[39] = status;
  rows[40] = *value; rows[41] = add(5);
  rows[42] = dlsym(process, "root_marker") == reinterpret_cast<void*>(marker);
  rows[43] = dlclose(library);
  rows[44] = dlsym(RTLD_DEFAULT, "lookup_add") == nullptr;
  rows[45] = dlerror() != nullptr; rows[46] = dlerror() == nullptr;
  rows[47] = dlsym(RTLD_DEFAULT, "pthread_condattr_setclock") == reinterpret_cast<void*>(clock);
  rows[48] = dlclose(process);
  rows[49] = dlsym(process, "root_marker") == nullptr;
  rows[50] = dlerror() != nullptr; rows[51] = dlerror() == nullptr;
  rows[52] = reinterpret_cast<int(*)()>(dlsym(RTLD_DEFAULT, "root_marker"))();
  rows[53] = dlerror() == nullptr; rows[54] = errno;
  void* first = dlopen(nullptr, RTLD_NOW); void* second = dlopen(nullptr, RTLD_LAZY);
  rows[55] = first != nullptr && first == second; rows[56] = dlclose(first);
  rows[57] = dlsym(second, "root_marker") == reinterpret_cast<void*>(marker);
  rows[58] = dlclose(second); rows[59] = dlclose(second); rows[60] = errno;
  rows[61] = dlerror() != nullptr; rows[62] = dlerror() == nullptr;
  rows[63] = reinterpret_cast<int(*)()>(dlsym(RTLD_DEFAULT, "root_marker"))();
  /* Release both callers from the same guest barrier. Loader hooks currently
   * complete synchronously, so this checks publication/refcount ownership
   * under competing guest callers; it does not exercise overlapping
   * resumable initialization transactions. */
  ready = 0; go = 0;
  pthread_t load_threads[2]{};
  rows[76] = pthread_create(&load_threads[0], nullptr, load_library, &loader_callers[0]);
  rows[77] = pthread_create(&load_threads[1], nullptr, load_library, &loader_callers[1]);
  while (Atomic::load_acquire(&ready) != 2) if (sched_yield()) return 96;
  Atomic::release_store(&go, 1u);
  rows[78] = pthread_join(load_threads[0], nullptr);
  rows[79] = pthread_join(load_threads[1], nullptr);
  rows[80] = loader_callers[0].handle != nullptr && loader_callers[0].handle == loader_callers[1].handle;
  rows[81] = loader_callers[0].add != nullptr && loader_callers[0].add == loader_callers[1].add;
  rows[82] = loader_callers[0].value;
  rows[83] = loader_callers[1].value;
  rows[84] = loader_callers[0].handle && dlclose(loader_callers[0].handle) == 0;
  rows[85] = dlsym(loader_callers[1].handle, "lookup_add") == reinterpret_cast<void*>(loader_callers[1].add);
  rows[86] = loader_callers[1].handle && dlclose(loader_callers[1].handle) == 0;
  rows[87] = dlsym(loader_callers[1].handle, "lookup_add") == nullptr;
  rows[88] = dlerror() != nullptr;
  void* reloaded = dlopen("/tmp/java-zero-lookup.so.wasm", RTLD_NOW | RTLD_LOCAL);
  auto reloaded_add = reloaded ? reinterpret_cast<int(*)(int)>(dlsym(reloaded, "lookup_add")) : nullptr;
  rows[89] = reloaded != nullptr;
  rows[90] = reloaded_add && reloaded_add(5) == 42;
  rows[91] = reloaded && dlclose(reloaded) == 0;
  lookup_scope_observe(rows + 92);
  return write(1, rows, sizeof(rows)) == sizeof(rows) ? 0 : 95;
}
