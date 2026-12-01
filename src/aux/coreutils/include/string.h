#ifndef WASTE_COREUTILS_STRING_H
#define WASTE_COREUTILS_STRING_H

#include_next <string.h>

/* config.site selects Gnulib's real memrchr implementation. Its declaration
   stays in this package, since the public guest libc has no such provider. */
#ifdef __cplusplus
extern "C" {
#endif
void *memrchr(const void *, int, size_t);
#ifdef __cplusplus
}
#endif

#endif
