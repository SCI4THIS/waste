#include <stdlib.h>
#include <string.h>
static unsigned runs;
__attribute__((constructor)) static void initialize(void) {
    runs++;
    const char *mode = getenv("WASTE_CTOR_MODE");
    if (mode && !strcmp(mode, "nested-trap")) __builtin_trap();
}
int java_ctor_leaf_marker(void) { return 202; }
int java_ctor_leaf_runs(void) { return runs; }
