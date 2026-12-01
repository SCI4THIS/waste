#include "runtime/os.hpp"
#include "runtime/java.hpp"
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <waste/memory.h>

static waste_memory_budget sample;
static unsigned fatal_calls;
static const char* fatal_message;
void vm_exit_during_initialization(const char* message, const char*) { ++fatal_calls; fatal_message = message; }
extern "C" int waste_get_memory_budget(waste_memory_budget* output) { *output = sample; return 0; }
int main() {
  uint32_t r[12] = {}; unsigned n = 0;
  sample.version = WASTE_MEMORY_BUDGET_VERSION;
  physical_memory_size_type value = UINT64_C(0x123456789abcdef0);
  r[n++] = !os::free_memory(value); r[n++] = value == UINT64_C(0x123456789abcdef0);
  r[n++] = os::physical_memory() == 0; r[n++] = fatal_calls;
  r[n++] = fatal_message && !strcmp(fatal_message, "WASTE JVM requires an enforced guest memory budget");
  sample.flags = WASTE_MEMORY_BUDGET_ACCOUNTED; sample.limit_pages = 2; sample.used_pages = 3;
  r[n++] = !os::available_memory(value); r[n++] = value == UINT64_C(0x123456789abcdef0);
  r[n++] = os::physical_memory() == 0; r[n++] = fatal_calls;
  sample.limit_pages = UINT64_C(100000); sample.used_pages = 0;
  r[n++] = os::physical_memory() == UINT64_C(4294967296);
  r[n++] = os::free_memory(value) && value == UINT64_C(4294967296);
  r[n++] = fatal_calls == 2;
  return write(1, r, n * 4) == ssize_t(n * 4) ? 0 : 1;
}
