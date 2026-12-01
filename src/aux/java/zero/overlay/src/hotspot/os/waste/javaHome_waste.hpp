/* Licensed under GPL version 2, as provided in the pinned OpenJDK LICENSE. */
#ifndef OS_WASTE_JAVA_HOME_WASTE_HPP
#define OS_WASTE_JAVA_HOME_WASTE_HPP
#include <stddef.h>

// Resolve an explicit absolute home, a relocatable <home>/bin executable,
// or the installed WASTE image. Output is unchanged on failure.
int waste_java_home_resolve(const char* requested, const char* executable,
                            char* output, size_t capacity);
#endif
