/* Licensed under GPL version 2, as provided in the pinned OpenJDK LICENSE. */
#include "safefetch_waste.hpp"
#include <errno.h>
#include <string.h>
#include <waste/memory.h>

static_assert(sizeof(intptr_t) == 4 && sizeof(int) == 4, "WASTE Zero uses wasm32 words");

int SafeFetch32_impl(int* address, int fallback) {
  int saved = errno;
  uint32_t bits = 0;
  int status = waste_probe_read32(address, &bits);
  errno = saved;
  int result;
  memcpy(&result, &bits, sizeof(result));
  return status ? fallback : result;
}

intptr_t SafeFetchN_impl(intptr_t* address, intptr_t fallback) {
  return SafeFetch32_impl(reinterpret_cast<int*>(address), int(fallback));
}
