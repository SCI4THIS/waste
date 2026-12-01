#ifndef WASTE_LIMITS_H
#define WASTE_LIMITS_H

#include <waste/abi/limits.h>
#define PATH_MAX WASTE_PATH_MAX_BYTES
#define NAME_MAX 255

/* The fixed guest execution encoding is UTF-8. Retain the compiler's integer
 * bounds while overriding its freestanding single-byte encoding fallback. */
#undef MB_LEN_MAX
#define MB_LEN_MAX 4
#include_next <limits.h>

#endif
