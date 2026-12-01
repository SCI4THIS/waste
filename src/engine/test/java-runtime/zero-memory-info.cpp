#include "runtime/os.hpp"
#include "runtime/java.hpp"
#include <stdint.h>
#include <sys/mman.h>
#include <unistd.h>
#include <waste/memory.h>

static unsigned fatal_calls;
void vm_exit_during_initialization(const char*, const char*) { ++fatal_calls; }
int main() {
  uint32_t r[18] = {};
  waste_memory_budget before{}, after{}, released{};
  r[0] = !waste_get_memory_budget(&before);
  physical_memory_size_type total = os::physical_memory(), free_before = 0, free_after = 0, available = 0;
  r[1] = before.version == WASTE_MEMORY_BUDGET_VERSION && before.flags == WASTE_MEMORY_BUDGET_ACCOUNTED;
  r[2] = total == (before.limit_pages < 65536 ? before.limit_pages : 65536) * UINT64_C(65536);
  r[3] = os::free_memory(free_before);
  r[4] = free_before > 0 && free_before <= total && !(free_before % 65536);
  r[5] = os::available_memory(available);
  r[6] = available <= total && !(available % 65536);
  const size_t page = getpagesize();
  void* mapping = mmap(nullptr, page, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  r[7] = mapping != MAP_FAILED;
  if (mapping == MAP_FAILED) return 90;
  *static_cast<volatile uint8_t*>(mapping) = 42;
  r[8] = !waste_get_memory_budget(&after);
  r[9] = after.used_pages > before.used_pages;
  r[10] = os::free_memory(free_after);
  r[11] = free_after < free_before;
  r[12] = !munmap(mapping, page);
  r[13] = !waste_get_memory_budget(&released);
  r[14] = released.used_pages < after.used_pages;
  r[15] = fatal_calls == 0;
  r[16] = uint32_t(before.limit_pages); r[17] = uint32_t(before.limit_pages >> 32);
  return write(1, r, sizeof(r)) == sizeof(r) ? 0 : 91;
}
