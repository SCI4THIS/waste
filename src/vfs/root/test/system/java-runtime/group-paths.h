#ifndef WASTE_GROUP_PATHS_H
#define WASTE_GROUP_PATHS_H
#include <stdlib.h>
static int group_test_path(char *out, size_t capacity, const char *name, int library) {
    const char *directory = getenv("WASTE_GROUP_TEST_DIR");
    int guest_directory = directory == NULL;
    if (!directory) {
#ifdef WASTE_SHARED_MEMORY_V1
        directory = library ? "/usr/lib/waste/shared-v1" : "/tmp";
#else
        directory = library ? "/usr/lib" : "/tmp";
#endif
    }
    size_t used = 0;
    while (*directory && used + 1 < capacity) out[used++] = *directory++;
    if (*directory || used + 2 >= capacity) return 0;
    out[used++] = '/';
#ifndef WASTE_SHARED_MEMORY_V1
    if (guest_directory && !library) {
        const char *prefix = "legacy-";
        while (*prefix && used + 1 < capacity) out[used++] = *prefix++;
        if (*prefix) return 0;
    }
#else
    (void)guest_directory;
#endif
    while (*name && used + 1 < capacity) out[used++] = *name++;
    if (*name) return 0;
    out[used] = 0;
    return 1;
}
#endif
