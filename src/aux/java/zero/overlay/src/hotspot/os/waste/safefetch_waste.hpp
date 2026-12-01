/* Licensed under GPL version 2, as provided in the pinned OpenJDK LICENSE. */
#ifndef OS_WASTE_SAFEFETCH_WASTE_HPP
#define OS_WASTE_SAFEFETCH_WASTE_HPP

#include <stdint.h>

int SafeFetch32_impl(int* address, int fallback);
intptr_t SafeFetchN_impl(intptr_t* address, intptr_t fallback);

#endif
