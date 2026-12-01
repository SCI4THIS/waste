/* Licensed under GPL version 2, as provided in the pinned OpenJDK LICENSE. */
#include "runtime/java.hpp"
#include "runtime/os.hpp"
#include <stdint.h>
#include <waste/memory.h>

// The session limit accounts retained resident guest pages across all its
// processes. It is an enforced guest quota, not a host RAM measurement.
static bool memory_budget(struct waste_memory_budget* budget) {
  if (waste_get_memory_budget(budget) || budget->version != WASTE_MEMORY_BUDGET_VERSION ||
      !(budget->flags & WASTE_MEMORY_BUDGET_ACCOUNTED) || !budget->limit_pages ||
      budget->used_pages > budget->limit_pages) return false;
  return true;
}
static uint64_t addressable_pages(uint64_t pages) {
  // A wasm32 JVM cannot use more than 4 GiB of guest address space.
  const uint64_t wasm32_pages = UINT64_C(65536);
  return pages < wasm32_pages ? pages : wasm32_pages;
}
physical_memory_size_type os::physical_memory() {
  struct waste_memory_budget budget;
  if (!memory_budget(&budget)) {
    vm_exit_during_initialization("WASTE JVM requires an enforced guest memory budget");
    return 0;
  }
  return addressable_pages(budget.limit_pages) * UINT64_C(65536);
}
bool os::free_memory(physical_memory_size_type& value) {
  struct waste_memory_budget budget;
  if (!memory_budget(&budget)) return false;
  value = addressable_pages(budget.limit_pages - budget.used_pages) * UINT64_C(65536);
  return true;
}
bool os::available_memory(physical_memory_size_type& value) {
  return free_memory(value);
}
